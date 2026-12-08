// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "player.h"

#include <cameraunlock/logging/file_log.h>

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;

}  // namespace

Player::Player(const profile::Player& player, rt::Scene& scene) : scene_(&scene) {
    type_ = &rt::TypeNamed("player", player.component);
    if (player.object) object_.emplace(std::vector<profile::GateCheck>{*player.object}, scene, "[player]");
}

void* Player::Component(void* ctx) {
    if (!component_ || --framesToSearch_ <= 0) {
        framesToSearch_ = rt::kSearchEveryFrames;
        if (!object_) {
            component_ = scene_->FirstComponent(ctx, *type_);
        } else {
            // The one on the player's own GameObject: other characters can carry
            // the same component.
            component_ = nullptr;
            if (void* object = object_->Object(ctx)) {
                std::size_t seen = 0;
                for (void* c : scene_->Components(ctx, *type_)) {
                    ++seen;
                    if (scene_->GameObjectOf(ctx, c) == object) {
                        component_ = c;
                        break;
                    }
                }
                if (!saidObject_) {
                    saidObject_ = true;
                    log::Line("player: %s on the player's GameObject is %s of %zu in the scene", rt::Tdb::Get().FullName(*type_).c_str(),
                              component_ ? "one" : "none", seen);
                }
            }
        }
    }
    // A component freed under us, or its memory handed to something else, no
    // longer reads as its type.
    if (component_ && !rt::Scene::Is(component_, type_)) component_ = nullptr;
    return component_;
}

void* Player::Root(void* ctx) {
    void* component = Component(ctx);
    return component ? scene_->TransformOf(ctx, component) : nullptr;
}

void* Player::Object(void* ctx) {
    void* component = Component(ctx);
    return component ? scene_->GameObjectOf(ctx, component) : nullptr;
}

}  // namespace uht::re
