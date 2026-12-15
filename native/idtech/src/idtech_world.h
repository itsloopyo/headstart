// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <cameraunlock/camera/lean_clamp.h>
#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/rendering/hud_frame.h>

#include "hud_shape.h"
#include "id_frame.h"
#include "idtech_discovery.h"
#include "idtech_swf_flat.h"
#include "live_objects.h"
#include "pose_applier.h"

// What id Tech 4's render world offers beyond the view: the lights the game
// hands it and its own trace against the models it draws, and the Flash HUD.
// Discovery finds the light and trace functions only in a 32-bit game, and
// their calls and detours are written for x86's __thiscall (this in ecx, the
// callee pops its arguments). idSWF::RenderSprite is found in both, and
// hud::InstallSwf hooks it in a 64-bit game.
namespace uht::idtech::world {

// The player's view of one frame, from the render function: as the game gave
// it and as it is drawn, in engine units and axes, with the drawn field of
// view in degrees and the render world it is drawn through.
struct FrameView {
    std::int32_t viewId = 0;
    idt::Vec3 cleanEye, drawnEye;
    idt::Mat3 cleanAxis, drawnAxis;
    float fovX = 0, fovY = 0;
    std::uintptr_t renderWorld = 0;
    // How far ahead of the clean eye, along its forward, the game's own aim
    // trace ends ([reticle] aim_point); 0 or infinite where nothing says, and
    // the render world's trace or distance_m gives the aim's end instead.
    float aimDepth = 0;
};

// Render thread, from inside the render function, for the player's view only.
void NoteView(const FrameView& v);
// Render thread, for a frame the pose was not put on: the view lights and
// the crosshair go back to where the game puts them.
void NoteNoView();

// Where `target` lands in the drawn view of `v`, -1 to 1 across it, right
// and up positive. Past the edge it is beyond -1 or 1, so a crosshair moved
// there is clipped off the screen rather than put back at the centre. False
// when it is behind the eye or so near the side of it that the projection
// runs away.
inline bool AimOnScreen(const FrameView& v, const idt::Vec3& target, float& x, float& y) {
    const idt::Vec3 d{target.x - v.drawnEye.x, target.y - v.drawnEye.y, target.z - v.drawnEye.z};
    const auto along = [&d](const float* r) { return d.x * r[0] + d.y * r[1] + d.z * r[2]; };
    const double ahead = along(v.drawnAxis.Row(0));
    const double length = std::sqrt(static_cast<double>(d.x) * d.x + static_cast<double>(d.y) * d.y + static_cast<double>(d.z) * d.z);
    constexpr double kHalfDegToRad = 3.14159265358979323846 / 360.0;
    const double tanX = std::tan(v.fovX * kHalfDegToRad), tanY = std::tan(v.fovY * kHalfDegToRad);
    // 0.05 of the way ahead is about 87 degrees off the view's axis.
    if (!(ahead > 0.05 * length && tanX > 0 && tanY > 0)) return false;
    // The axis's second row points left, so right is its negative.
    x = static_cast<float>(-along(v.drawnAxis.Row(1)) / ahead / tanX);
    y = static_cast<float>(along(v.drawnAxis.Row(2)) / ahead / tanY);
    return true;
}

// How far a crosshair drawn at the screen's centre moves, in pixels of a
// `width` by `height` screen with y down, to sit where AimOnScreen put the aim.
inline void CursorShift(float aimX, float aimY, float width, float height, float& dx, float& dy) {
    dx = aimX * width * 0.5f;
    dy = -aimY * height * 0.5f;
}

// The drawn picture's width over its height, from the view's field of view.
inline double PictureShape(const FrameView& v) {
    constexpr double kHalfDegToRad = 3.14159265358979323846 / 360.0;
    return std::tan(v.fovX * kHalfDegToRad) / std::tan(v.fovY * kHalfDegToRad);
}

// How far a crosshair resting at the centre of a `hudWidth` by `hudHeight` HUD
// moves, in the HUD's units (x right, y down or with `yUp` up), to sit where
// AimOnScreen put the aim (`aimX`, `aimY`). The Great Circle's logic UI canvas
// and The Dark Ages' idUi canvas were each read in the game at 16:9 only (3840
// by 2160 at a 3840 by 2160 render, the Great Circle mod's notes 2026-09-16;
// 18.92 by 10.64 units in a 1280 by 720 window, w-doom-darkages-2 runs 11 and
// 13, 2026-11-09), so how either is laid over a screen of another shape is not
// known.
// The HUD is placed on only while it, the drawn picture (`pictureShape`, width
// over height) and the `screenWidth` by `screenHeight` window are one shape
// (hud_shape.h); otherwise the reason it is not, and `dx`, `dy` are left alone.
inline std::string CentredHudShift(float aimX, float aimY, float hudWidth, float hudHeight, bool yUp, double pictureShape,
                                   double screenWidth, double screenHeight, float& dx, float& dy) {
    namespace rendering = ::cameraunlock::rendering;
    std::string why = ::uht::hud::UnknownScalingUnsettled(hudWidth, hudHeight, pictureShape, screenWidth, screenHeight);
    if (!why.empty()) return why;
    const rendering::HudSpace space{hudWidth, hudHeight, 0, yUp ? hudHeight : 0.0, yUp, rendering::HudScaleMode::Stretch};
    const rendering::HudPoint at = rendering::NdcToHud({aimX, aimY}, rendering::FullPicture(screenWidth, screenHeight), space);
    dx = static_cast<float>(at.x - hudWidth * 0.5);
    dy = static_cast<float>(at.y - hudHeight * 0.5);
    return {};
}

// The size of the gui model an id Tech 6 Flash screen is drawn into, in the
// units its sprites' matrices place them in: idSWF::Render scales the root
// sprite to fit this (NewColossus_x64vk.exe 0x8710f0 reads it from the
// idRenderModelGui it is handed). With useVirtualSize it is the virtual size
// over the model's scale, otherwise the viewport's. Wolfenstein II's HUD gui
// flips y in both, so only their ratio is positive: virtual size 2 by -2 over
// scale 0.0015625 by -0.00277778 in a 1280 by 720 window (read in the game
// 2026-11-07). False when it comes out empty or not finite.
inline bool SwfGuiSize(bool useVirtual, float virtualWidth, float virtualHeight, float scaleX, float scaleY, const std::int32_t (&viewport)[4],
                       float& width, float& height) {
    if (useVirtual) {
        if (scaleX == 0 || scaleY == 0) return false;
        width = virtualWidth / scaleX;
        height = virtualHeight / scaleY;
    } else {
        width = static_cast<float>(viewport[2] - viewport[0]);
        height = static_cast<float>(viewport[3] - viewport[1]);
    }
    return std::isfinite(width) && std::isfinite(height) && width > 0 && height > 0;
}

// The size of DOOM Eternal's SWF draw context, which idSWF::Render sets to
// the gui's own width and height before it draws (FindSwfDrawSize): taken as
// it is, false when empty, negative or not finite.
inline bool DrawContextSize(float drawWidth, float drawHeight, float& width, float& height) {
    if (!std::isfinite(drawWidth) || !std::isfinite(drawHeight) || drawWidth <= 0 || drawHeight <= 0) return false;
    width = drawWidth;
    height = drawHeight;
    return true;
}

// The eye and axis of a view the game built alongside the frame's clean one,
// moved and turned the way the head pose moved and turned the clean view
// into the drawn one: the pose in the clean view's own frame, put on this
// view's. A view equal to the clean one comes out equal to the drawn one.
inline void CarryPose(const FrameView& v, idt::Vec3& eye, idt::Mat3& axis) {
    const auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const idt::Vec3 moved{v.drawnEye.x - v.cleanEye.x, v.drawnEye.y - v.cleanEye.y, v.drawnEye.z - v.cleanEye.z};
    const float movedRow[3] = {moved.x, moved.y, moved.z};
    idt::Mat3 out;
    idt::Vec3 e = eye;
    for (int j = 0; j < 3; ++j) {
        // How far the eye moved along the clean view's row j, put along this view's row j.
        const float along = dot(movedRow, v.cleanAxis.Row(j));
        e.x += along * axis.Row(j)[0];
        e.y += along * axis.Row(j)[1];
        e.z += along * axis.Row(j)[2];
    }
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) {
            float sum = 0;
            for (int j = 0; j < 3; ++j) sum += dot(v.drawnAxis.Row(i), v.cleanAxis.Row(j)) * axis.Row(j)[k];
            out.m[i * 3 + k] = sum;
        }
    eye = e;
    axis = out;
}

inline bool SameView(const idt::Vec3& eyeA, const idt::Mat3& axisA, const idt::Vec3& eyeB, const idt::Mat3& axisB) {
    constexpr float kClose = 1e-4f;
    for (int i = 0; i < 9; ++i)
        if (std::fabs(axisA.m[i] - axisB.m[i]) > kClose) return false;
    return std::fabs(eyeA.x - eyeB.x) <= kClose && std::fabs(eyeA.y - eyeB.y) <= kClose && std::fabs(eyeA.z - eyeB.z) <= kClose;
}

// Where a point of the world has to be for the clean view to show it where the
// drawn view shows `point`: its place in the drawn view's own frame, put in
// the clean view's. Handed to a projection through the clean view, it comes
// out where the drawn picture has the point, behind the eye included. Both
// views are drawn at the one field of view.
inline idt::Vec3 AsCleanViewSees(const FrameView& v, const idt::Vec3& point) {
    const float d[3] = {point.x - v.drawnEye.x, point.y - v.drawnEye.y, point.z - v.drawnEye.z};
    idt::Vec3 out = v.cleanEye;
    for (int i = 0; i < 3; ++i) {
        const float* drawn = v.drawnAxis.Row(i);
        const float* clean = v.cleanAxis.Row(i);
        const float along = d[0] * drawn[0] + d[1] * drawn[1] + d[2] * drawn[2];
        out.x += along * clean[0];
        out.y += along * clean[1];
        out.z += along * clean[2];
    }
    return out;
}

// The eye and axis a view projection matrix was built from, row-major with the
// point as a column: across, up and depth are rows 0, 1 and 3. False when
// those rows are no view's.
inline bool ViewOfProjection(const float* m, idt::Vec3& eye, idt::Mat3& axis) {
    // The axis's rows point ahead, left and up.
    constexpr int kRows[3] = {12, 0, 4};
    constexpr float kSigns[3] = {1, -1, 1};
    eye = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        const float* r = m + kRows[i];
        const float length = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
        if (!(length > 0)) return false;
        // The row is zero at the eye.
        const float along = -r[3] / length;
        eye.x += along * r[0] / length;
        eye.y += along * r[1] / length;
        eye.z += along * r[2] / length;
        for (int k = 0; k < 3; ++k) axis.m[i * 3 + k] = kSigns[i] * r[k] / length;
    }
    return idt::Finite(eye) && idt::Orthonormal(axis);
}

// How far to move a model the game placed from the clean eye, when the view
// is drawn from `lean` away from it. Moved by this, the line from the drawn
// eye through the model meets the line from the clean eye through it at
// `aimDepth` along the clean `forward`: a crosshair there stays on the shot
// when `aimDepth` is how far ahead the shot lands. A model at the eye moves
// with the whole lean and one at `aimDepth` not at all; an infinite
// `aimDepth` moves every model with the whole lean.
inline idt::Vec3 NearModelShift(const idt::Vec3& at, const idt::Vec3& cleanEye, const float* forward, const idt::Vec3& lean,
                                float aimDepth) {
    const float along = (at.x - cleanEye.x) * forward[0] + (at.y - cleanEye.y) * forward[1] + (at.z - cleanEye.z) * forward[2];
    const float k = along > 0 ? 1.0f - std::min(along / aimDepth, 1.0f) : 1.0f;
    return {k * lean.x, k * lean.y, k * lean.z};
}

// The torch follows the head. Doom 3 lights the player's flashlight (and
// every other view light: a weapon's muzzle flash, the PDA's glow) with a
// renderLight_t whose allowLightInViewID is the player's viewID, so only the
// player's own view sees it, and hands it to UpdateLightDef every frame from
// the weapon's joint (DOOM-3 and DOOM-3-BFG neo/game/Weapon.cpp
// UpdateFlashPosition, PresentWeapon). Such a light that is not a point light
// is turned for the call by the player's LightMultiplier times the turn the
// head pose put on the player's view, its axis about its own origin and its
// origin about the drawn eye, then put back.
namespace light {

// Where renderLight_t keeps the axis, origin, allowLightInViewID and point
// light flag is read from the code (Discovery::light).
void Install(const Discovery& d, double multiplier);

}  // namespace light

// The crosshair on the clean aim. BFG's HUD is a Flash screen whose
// crosshairs are sprites at the screen's centre (DOOM-3-BFG
// neo/d3xp/menus/MenuScreen_HUD.cpp: "crosshairCombat", "crosshairGrabber",
// "crosshairTalk" in "_center"). Each sprite named in the profile is drawn
// with its screen matrix moved from the centre to where the clean aim lands in
// the drawn view: what the render world's trace meets along the clean aim, or
// the point `distanceCm` down it.
//
// Doom 3's crosshair is a GUI of its own (the player's cursor GUI,
// guis/cursor.gui), drawn at the centre of the GUIs' 640 by 480 after the
// HUD (DOOM-3 neo/game/Player.cpp idPlayer::DrawHUD). Each GUI named in the
// profile has its desktop window drawn moved from the centre to where the
// clean aim lands: idWindow::Redraw(x, y) offsets the whole window tree.
//
// Wolfenstein II's HUD is a Flash screen drawn through the same
// idSWF::RenderSprite in 64 bits (rcx swf, rdx the idRenderModelGui it is
// drawn into, r8 the sprite instance, r9 its swfRenderState_t), and moves
// with the drawn view: the crosshair and the interaction prompt stay at the
// centre under a head turn. Each sprite named in the profile is drawn with
// its matrix moved by where the clean aim lands, in the gui's own units, with
// the offsets the type tables give.
namespace hud {

void Install(const Discovery& d, std::vector<std::string> sprites, double distanceCm, double cmPerUnit);
void InstallGuis(const Discovery& d, std::vector<std::string> guis, double distanceCm, double cmPerUnit);

#if !defined(_WIN64)
// BRINK's crosshair is an sdUI window (gui hud: crosshairParent), centred on
// its desktop, with every part of it laid out inside it. Each window named in
// the profile has its rect set, as sdUIWindow::ApplyLayout lays it out, to
// the rect the game gave it moved from the centre to where the clean aim
// lands, in the desktop's own size. The aim is placed from AimWindows on;
// the windows move once InstallWindows has hooked the layout in the module
// that holds sdUI (gamex86.dll, which loads after the backend).
void AimWindows(const Discovery& d, std::vector<std::string> windows, double distanceCm, double cmPerUnit);
void InstallWindows(const SdUi& ui);
#endif

#if defined(_WIN64)
// Where the 64-bit sprite hook reads, from the type tables.
struct SwfLayout {
    // The SWF's name for the log (the RenderSprite error's %s): idSWF.filename's
    // char*, or with `swfResource` set, idSWF.resourceSWF's idResource.name,
    // as in DOOM Eternal, whose idSWF has no filename.
    std::int32_t swfResource = -1;
    std::int32_t swfName = 0;
    std::int32_t spriteName = 0;    // idSWFSpriteInstance.name plus the str of its idDeduplicatedString or idAtomicString: the name's char*
    std::int32_t stateSize = 0;     // sizeof(swfRenderState_t)
    std::int32_t stateTx = 0;       // swfRenderState_t.matrix plus swfMatrix_t.tx
    std::int32_t stateTy = 0;       // swfRenderState_t.matrix plus swfMatrix_t.ty
    std::int32_t guiViewport = 0;   // idRenderModelGui.viewport, an idScreenRect of four ints x1 y1 x2 y2
    idt::Bit guiUseVirtual;         // idRenderModelGui.useVirtualSize
    std::int32_t guiVirtualWidth = 0;   // idRenderModelGui.virtualWidthScale
    std::int32_t guiVirtualHeight = 0;  // idRenderModelGui.virtualHeightScale
    std::int32_t guiScale = 0;      // idRenderModel.g plus idRenderModelParms.scale, an idVec3
    // DOOM Eternal: the gui is idSWF::Render's draw context, with its width
    // and height floats here (FindSwfDrawSize), and the idRenderModelGui
    // fields above are not read. -1 otherwise.
    std::int32_t drawSize = -1;
    // DOOM Eternal: shapes are drawn from flattened global transforms
    // (idtech_swf_flat.h), so those are what is moved, not the render state.
    bool flat = false;
    swf::FlatLayout flatLayout;
};

// Where the sprite hook reads, from the type tables; empty `why` when every
// offset was found. `drawContext` is set where the tables give
// idRenderModelGui no fields (DOOM Eternal holds a record with size
// 0xffffffff and none): the sprites are drawn into idSWF::Render's draw
// context, whose size is found in the code (FindSwfDrawSize).
SwfLayout SwfLayoutOf(const idt::TypeInfo& types, bool& drawContext, std::string& why);

void InstallSwf(const Discovery& d, std::vector<std::string> sprites, const SwfLayout& layout, double distanceCm, double cmPerUnit,
                const std::string& aimText);

// Indiana Jones and the Great Circle's logic UI crosshair (LogicUiCrosshair):
// the controller is caught in its update, and when the element it points at
// is drawn, its sprite is first put where the clean aim lands, through the
// game's own position setter. The element rests at the canvas's centre (the
// mod for the game read 1920, 1080 of a 3840 by 2160 canvas in the running
// game, indiana-jones-and-the-great-circle-headtracking's notes
// 2026-09-16), so the canvas is twice its resting place. `layoutAt` is
// idLogicUIElement.layoutRectangle, whose x and y are that resting place.
void InstallLogicUi(const Discovery& d, const LogicUiShape& shape, const LogicUiCrosshair& found, std::int32_t layoutAt, double distanceCm,
                    double cmPerUnit);

// The logic UI's world markers (LogicUiMarkers), each projected through a
// copy of the view it is handed carried by the head pose (CarryPose), so it
// stays on what it marks. `viewSize` is sizeof(renderView_t), what is copied.
void InstallLogicUiMarkers(const LogicUiMarkers& found, std::int32_t viewSize);

// The Flash HUD's world markers (HudProjection): each point is handed to the
// game's projection as AsCleanViewSees puts it, so a marker stays on what it
// marks and the game's own edge of screen and behind the eye cases are judged
// by the drawn view. The clean view is the one the projection's matrix holds:
// the last view noted may be a frame older, which would shift a near marker
// as the player moves with the head turned.
void InstallHudProjection(const HudProjection& found);

// Where the fitted view keeps its eyes and axis, for the markers' copies:
// the render function's view and the markers' are both a renderView_t.
void NoteViewLayout(const std::vector<std::int32_t>& origins, std::int32_t axis);

// Where the idUi canvas crosshair's widgets keep what InstallCanvas reads,
// from the type tables: the screen widget's views (an idList of shared
// pointers to views), a shape view's handle and canvas object, the canvas
// object's root handle, and the screen's weak pointers to its crosshairs,
// whose shapes are the screen's children.
struct CanvasParts {
    // An idList's storage pointer and count (idt::ListLayoutOf).
    std::int32_t listData = 0;
    std::int32_t listNum = 0;
    // A shared or weak pointer's idSharedPtrData*, and that block's pointer
    // to the object.
    std::int32_t ptrData = 0;
    std::int32_t ptrObject = 0;
    std::int32_t viewsAt = 0;
    std::int32_t shapeAt = 0;
    std::int32_t canvasObjectAt = 0;
    std::int32_t rootShapeAt = 0;
    std::vector<std::int32_t> crosshairsAt;
};

// The idUi canvas crosshair (idtech_canvas.h): `screen` is the HUD screen
// widget that holds the crosshairs, and the two pools are found by their
// vtables and the canvas id the screen's shape handle names. Each frame the
// screen and every shape under it are drawn moved by where the clean aim
// lands, and moved back when it is not on screen or no pose is drawn. The
// pools' release and resize slots, the two that free their columns, are
// hooked so neither runs while a frame reads or writes them.
void InstallCanvas(const Discovery& d, idt::Shape screen, idt::Shape templatePool, idt::Shape viewPool, const PoolRelease& templateRelease,
                   const PoolRelease& viewRelease, const CanvasParts& parts, double distanceCm, double cmPerUnit);
#endif

}  // namespace hud

// Keeps a lean out of walls with the render world's own Trace (static models
// only, so the player's body and the monsters do not stop it): a sphere swept
// out of line traces (core's LineSweepQuery).
class LeanTrace {
public:
    // `cmPerUnit` converts the neutral frame's centimetres to engine units.
    LeanTrace(const Discovery& d, double radiusCm, double cmPerUnit);

    // The render world the frame's view is drawn through, for this frame's
    // query.
    view::LeanQuery Query(std::uintptr_t renderWorld) {
        world_ = renderWorld;
        return {&cameraunlock::camera::LineSweepTravelQuery, &sweep_};
    }

private:
    static cameraunlock::camera::LineHit Cast(void* self, const cameraunlock::math::Vec3& start,
                                              const cameraunlock::math::Vec3& direction, float length);

    const Discovery& d_;
    double cmPerUnit_;
    cameraunlock::camera::LineSweep sweep_;
    std::uintptr_t world_ = 0;
};

}  // namespace uht::idtech::world
