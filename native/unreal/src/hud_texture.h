// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include <cameraunlock/unreal/ue_reflection.h>

// The crosshair of a game whose HUD draws it on its canvas as a small texture
// at the middle of the screen ([reticle] hud): AHUD::DrawTexture or
// DrawTextureSimple, called by the HUD Blueprint each frame (The Vanishing of
// Ethan Carter Redux's dot). The middle is where the clean view aims; with
// the head turned the shot goes elsewhere in the drawn frame. Both natives are
// detoured, and each draw a HUD of the named class makes of a small quad
// centred on its canvas is moved to where the aim point lands, through the
// HUD's own Project, which projects through the view the canvas draws (the
// tracked one).
namespace uht::reticle {

namespace cu = ::cameraunlock::unreal;

// What a HUD hands DrawTexture, in canvas pixels before the engine scales
// it: the top left, the size (0 for DrawTextureSimple, which takes the
// texture's own), the scale, and whether the scale moves the position too.
struct Quad {
    float x = 0, y = 0, w = 0, h = 0, scale = 1;
    bool scalePosition = false;
};

// Whether `q` drawn on a canvas `clipX` by `clipY` is the crosshair: no wider
// or taller than a fifth of the canvas and centred on it within an eighth of
// it. With no size known (DrawTextureSimple) its top left must be within a
// fortieth: a dot's corner is a few pixels off the middle, a large texture's
// far.
inline bool IsCentredQuad(const Quad& q, float clipX, float clipY) {
    if (!(clipX > 0 && clipY > 0) || !(q.scale > 0) || !std::isfinite(q.x) || !std::isfinite(q.y)) return false;
    const float w = q.w * q.scale, h = q.h * q.scale;
    if (w > clipX / 5 || h > clipY / 5) return false;
    const float k = q.scalePosition ? q.scale : 1.0f;
    const float cx = q.x * k + w / 2, cy = q.y * k + h / 2;
    const float slack = q.w > 0 && q.h > 0 ? 8.0f : 40.0f;
    return std::fabs(cx - clipX / 2) <= clipX / slack && std::fabs(cy - clipY / 2) <= clipY / slack;
}

// How far to move `q`'s position arguments so the quad goes `dx`, `dy` canvas
// pixels: the engine multiplies the position by the scale when told to.
inline std::pair<float, float> PositionMove(const Quad& q, float dx, float dy) {
    const float k = q.scalePosition ? q.scale : 1.0f;
    return {dx / k, dy / k};
}

// How far the crosshair's quad goes from the middle of a canvas `clipX` by
// `clipY`, in canvas pixels, for an aim the HUD's Project puts at `screen`: X
// and Y in canvas pixels, Z the depth, 0 behind the eye.
struct AimMove {
    float dx = 0, dy = 0;
    bool behind = false;
};
// Behind the drawn eye, or put away: this many canvases off, where nothing reads as the aim.
constexpr float kOffCanvas = 4;
inline AimMove MoveToAim(const cameraunlock::unreal::FVector& screen, float clipX, float clipY) {
    if (!(screen.Z > 0) || !std::isfinite(screen.X) || !std::isfinite(screen.Y))
        return {kOffCanvas * clipX, kOffCanvas * clipY, true};
    // Out of view in front: held at the edge it went out by.
    const double x = screen.X < 0 ? 0 : screen.X > clipX ? clipX : screen.X;
    const double y = screen.Y < 0 ? 0 : screen.Y > clipY ? clipY : screen.Y;
    return {static_cast<float>(x - clipX / 2), static_cast<float>(y - clipY / 2), false};
}

// The same for a crosshair no part of which is to be on a canvas `clipX` by `clipY`.
inline std::pair<float, float> MoveOffCanvas(const Quad& q, float clipX, float clipY) {
    return PositionMove(q, kOffCanvas * clipX, kOffCanvas * clipY);
}

// What the crosshair's quad is drawn by at a time: the game, the aim, or nothing on the canvas. Holds no lock.
class HudAim {
public:
    enum class By { Game, Aim, Away };
    // What was said longer ago than this is not drawn by: the frame that said it has gone.
    static constexpr std::uint64_t kStaleMs = 250;

    void Set(const cameraunlock::unreal::FVector& aim, std::uint64_t nowMs) { aim_ = aim, by_ = By::Aim, saidMs_ = nowMs; }
    void PutAway(std::uint64_t nowMs) { by_ = By::Away, saidMs_ = nowMs; }
    void Clear() { by_ = By::Game; }
    By Now(std::uint64_t nowMs) const { return nowMs - saidMs_ <= kStaleMs ? by_ : By::Game; }
    const cameraunlock::unreal::FVector& Aim() const { return aim_; }

private:
    cameraunlock::unreal::FVector aim_{0, 0, 0};
    By by_ = By::Game;
    std::uint64_t saidMs_ = 0;
};

class HudTexture {
public:
    // Off the game thread, at install: finds both natives through their
    // thunks and detours them. Throws with what was not found.
    HudTexture(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
               const profile::Reticle& reticle);

    // Game thread, once a frame after the view is decided: the world point the
    // clean aim reaches, which the HUD's next draws are moved onto.
    void Update(const cameraunlock::unreal::FVector& aim);
    // Game thread, once a frame that shows a mark of ours instead: the crosshair is drawn off the canvas until the next
    // Update or Clear, or HudAim::kStaleMs without a call.
    void PutAway();
    // Game thread: the HUD draws the crosshair where it does until the next Update.
    void Clear();

    double DistanceCm() const { return distanceCm_; }

private:
    double distanceCm_;
};

}  // namespace uht::reticle
