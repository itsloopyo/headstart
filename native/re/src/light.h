// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include <cameraunlock/re_engine/scene.h>

#include "field_chain.h"
#include "profile.h"
#include "re_frame.h"
#include "rt/rt.h"

// A carried light that follows the head, not the aim (cameraunlock-core
// effects/head_follow_light.h). The beam's transform takes the camera's head turn
// times the player's LightMultiplier for the frame's drawing, and gets the game's own
// back after it. After resident-evil-requiem-headtracking
// src/camera/flashlight_hook.cpp.
namespace uht::re::light {

class Carrier {
public:
    // Finds the component's type and the fields to the beam and to what turns
    // with it. Throws naming what is missing.
    Carrier(const profile::Light& light, double multiplier, rt::Scene& scene);

    // Game thread, once the camera's pose is written: `clean` is the camera's
    // world matrix before the pose, `drawn` after. A second Apply before Restore
    // does nothing.
    void Apply(void* ctx, const Mat4& clean, const Mat4& drawn, double multiplier);
    // Whether Apply turned the beam this frame.
    bool Turned() const { return !written_.empty(); }
    // Puts back what Apply turned; nothing when it turned nothing.
    void Restore();
    // Lets go of the component, so the next Apply finds it again: the player is
    // gone, or a scene is changing.
    void Forget() { controller_ = nullptr; }

private:
    // What the profile turns: the beam first, then each of `also`, with what
    // its fields held last, for the log.
    struct Carried {
        FieldChain chain;
        void* object = nullptr;
        bool saidStray = false;
        bool saidFault = false;
    };
    // What one path holds and its transform, either null when there is none
    // this frame. False when reading it faulted. When an object between is not
    // the type the next step is read from, `stray` is its type and `strayStep`
    // that step.
    bool Find(void* ctx, const Carried& carried, void*& object, void*& transform, const rt::Type*& stray, int& strayStep);
    // The last step's object is a GameObject or a component, which has a transform.
    bool Placed(void* object) const;
    // Leads a world matrix by the head's turn, keeping the game's in `own`.
    // False when it faulted.
    static bool Lead(Mat4* world, const Mat4& clean, const Mat4& drawn, double multiplier, Mat4& own);

    rt::Scene* scene_;
    float multiplier_;
    const rt::Type* controllerType_ = nullptr;
    const rt::Type* gameObjectType_ = nullptr;
    const rt::Type* componentType_ = nullptr;
    std::vector<Carried> carried_;

    void* controller_ = nullptr;
    int framesToSearch_ = 0;
    // The world matrices turned this frame and the game's own; the beam's
    // first, and nothing else is turned without it.
    struct Written {
        Mat4* world;
        Mat4 own;
    };
    std::vector<Written> written_;
    int turnLogsLeft_ = 3;
};

}  // namespace uht::re::light
