// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <optional>
#include <stdexcept>

#include "reticle_kinds.h"
#include "session.h"

namespace uht::ue2::reticle {
namespace {

struct State {
    Hooks hooks;
    std::uintptr_t canvasClass = 0;
    std::optional<Property> clipX, clipY;
};
State g;

}  // namespace

double AimReach() {
    const Profile& profile = session::GameProfile();
    return profile.reticle->shared.distanceCm / profile.cmPerUnit;
}

void CanvasSize(std::uintptr_t canvas, float& width, float& height) {
    const Reflection& r = session::Refl();
    if (const std::uintptr_t cls = r.Class(canvas); cls != g.canvasClass) {
        g.canvasClass = cls;
        g.clipX = r.FindProperty(cls, "ClipX");
        g.clipY = r.FindProperty(cls, "ClipY");
        if (!g.clipX || !g.clipY) throw std::runtime_error(r.ClassName(canvas) + " has no ClipX and ClipY");
    }
    width = Or0<float>(canvas + g.clipX->offset);
    height = Or0<float>(canvas + g.clipY->offset);
}

void Start(const Hooks& hooks) {
    g.hooks = hooks;
    flash::Start(hooks.swfSetVariable);
}

void Install() {
    const std::optional<Reticle>& reticle = session::GameProfile().reticle;
    if (!reticle) return;
    if (reticle->material) material::Install(g.hooks.canvasDrawTile);
    if (reticle->window) window::Install(g.hooks.windowConfigureChild);
}

void Rest() {
    material::Rest();
    window::Rest();
}

void LetGo() {
    Rest();
    flash::PutBack();
}

void Place(const PosedView& view) {
    const Reticle& reticle = *session::GameProfile().reticle;
    if (reticle.window) window::Place(view);
    if (reticle.material) material::Keep(view);
}

void PutBackFlash() { flash::PutBack(); }

void PlaceFlash(const PosedView& view, const scene::Tangents& picture) { flash::Place(view, picture); }

void LevelChanged() {
    flash::LevelChanged();
}

#ifdef UHT_DEV_INPUT
std::uintptr_t DevSwfSetVariable() { return flash::SetVariable(); }
#endif

}  // namespace uht::ue2::reticle
