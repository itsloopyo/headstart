// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include <cameraunlock/rendering/hud_frame.h>

#include "discovery.h"
#include "frame.h"
#include "hud_shape.h"

// The crosshair gui's NGui layout, read and moved in place (reticle.h) at the
// offsets discovery found (NGuiLayout). Every read and write goes straight
// through the engine's pointers; the caller guards both calls against a fault.
namespace uht::nms::reticle {

// The size of the canvas the crosshair gui is laid out on for one draw, in the
// gui's own units: every size and place under it resolves in that space. The
// toolkit's render picks it by the gui's flags (CanvasRule) and hands it to the
// NGui renderer, which sets its orthographic space to 0..width by 0..height
// (RVA 0x203530 on the 2026-12-03 Steam build, through 0x2E81F30). Unless the
// globals byte the HUD's setup tests is set (RVA 0x998BC8), the HUD sets the
// crosshair gui's screen-shaped flag, and its canvas is the size RVA 0x2E013D0
// writes: the ints at +0x34 and +0x38 of the block it is handed, or under some
// settings another pair the game keeps, scaled up to at least 1080 high, and
// 1920 x 1080 in a few modes of its own. From 5120 x 1440 that is 5120 x 1440,
// not 1920 x 1080. The backend asks the game for it at each draw, so it never
// assumes a shape.
struct Canvas {
    float width = 0, height = 0;
};

// The canvas the render picks for a gui by `rule`: the gui's own size when its
// `own` byte is set, else what `screenSize(float[2])` writes when its `screen`
// byte is, else the fixed size.
template <class ScreenSize>
Canvas ChooseCanvas(const CanvasRule& rule, bool own, const float* ownSize, bool screen, ScreenSize screenSize) {
    if (own) return {ownSize[0], ownSize[1]};
    if (screen) {
        float size[2] = {rule.fixedWidth, rule.fixedHeight};
        screenSize(size);
        return {size[0], size[1]};
    }
    return {rule.fixedWidth, rule.fixedHeight};
}

// Why the canvas cannot be placed on the screen, or empty when it can: while it, the
// drawn picture and the game window are one shape (hud_shape.h). `pictureShape` is
// the render size's width over height, which ProjectAim draws the aim by.
inline std::string CanvasUnsettled(const Canvas& c, double pictureShape, double screenWidth, double screenHeight) {
    return hud::UnknownScalingUnsettled(c.width, c.height, pictureShape, screenWidth, screenHeight);
}

// Where `aim` lands on the canvas, x right and y down from its top-left corner, for
// a canvas CanvasUnsettled accepts: one shape with the picture, which fills it.
inline ::cameraunlock::rendering::HudPoint CanvasPoint(const Ndc& aim, const Canvas& c) {
    namespace rendering = ::cameraunlock::rendering;
    const rendering::HudSpace canvas{c.width, c.height, 0, 0, false, rendering::HudScaleMode::Stretch};
    return rendering::NdcToHud({aim.x, aim.y}, rendering::FullPicture(c.width, c.height), canvas);
}

// The inverse of CanvasPoint: where a canvas point lies on the picture.
inline Ndc CanvasNdc(double x, double y, const Canvas& c) {
    namespace rendering = ::cameraunlock::rendering;
    const rendering::HudSpace canvas{c.width, c.height, 0, 0, false, rendering::HudScaleMode::Stretch};
    const rendering::NdcPoint p = rendering::HudToNdc({x, y}, rendering::FullPicture(c.width, c.height), canvas);
    Ndc out;
    out.x = static_cast<float>(p.x);
    out.y = static_cast<float>(p.y);
    out.valid = std::isfinite(out.x) && std::isfinite(out.y);
    return out;
}

// What one draw moved, to put back after it: the game's values and ours, so a
// field the game itself wrote during the draw is left as the game wrote it.
struct Saved {
    float* x;
    float* y;
    float wasX, wasY;
    char* hidden;
    char was;
    float wroteX, wroteY;
    char wroteHidden;
};
inline constexpr int kMaxSaved = 32;

// Whether the gui has a RETICLE layer (`hasLayer`) and it is not hidden.
bool ReticleShown(const NGuiLayout& layout, std::uintptr_t gui, bool& hasLayer);

// Where an anchor the game drew at `at` (on the picture, CanvasNdc) goes; an
// invalid point hides its group.
using Target = std::function<Ndc(const Ndc& at)>;

// Moves each visible weapon group under the gui's RETICLE layer so its
// visible DOT, NORMAL or NOSHOOT anchor sits where `target` puts it, or hides
// the group when that does not project. The group's position is written as a
// percentage of the layer, the anchor's offset in the group kept, so whatever
// the game already moved (a ship's sights) is corrected by the remaining
// distance only. Each group moved is appended to `saved` (`n` of kMaxSaved
// used). False when the gui has no RETICLE layer.
bool Place(const NGuiLayout& layout, std::uintptr_t gui, const Canvas& canvas, const Target& target, Saved* saved, int& n);

// Puts back what Place moved, newest first, where the game has not written
// over it since.
void Restore(const Saved* saved, int n);

}  // namespace uht::nms::reticle
