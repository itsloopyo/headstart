// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "gate.h"
#include "player.h"
#include "profile.h"
#include "re_frame.h"
#include "sights.h"

// The arm that holds a carried light points it where the beam goes. The beam
// takes the view's head turn times the LightMultiplier (light.h); the arm's
// joints, shoulder to hand, take shares of that same world turn after the
// animation, so the hand and the light model in it end turned by all of it.
// The turn is the one the beam was given at the last frame's drawing, so the
// arm is a frame behind the beam. The beam keeps its own lead: in Resident
// Evil 2 the light took about 15% of the arm's turn at every stage tried from
// UpdateMotion to PrepareRendering, and a joint written just before or after
// BeginRendering is not drawn. Nothing turns while the sights are up: the
// hands are on the gun then, nor while the profile's held check says the
// light is not in the hand. The animation's own rotations are put back after
// EndRendering.
namespace uht::re::arm {

class Arm {
public:
    // Finds the joint methods and the held check and hooks the stages.
    // Throws naming what is missing.
    Arm(Player& player, const profile::Arm& arm, Sights& sights);

    // BeginRendering, once the beam is written: the camera's world matrix
    // before the pose and after it, and the multiplier the beam took. The next
    // frame's arm takes that turn.
    void Follow(const Mat4& clean, const Mat4& drawn, double multiplier);
    // Nothing for the arm next frame: no beam was turned, or the view is held.
    void Rest() { wanted_ = false; }
    // The world turn the arm gave the hand this frame; false when it gave none.
    bool Gave(Quat& turn) const;
#ifdef UHT_DEV_INPUT
    // Leaves the arm to the animation while set, to compare the beam with and without it.
    void SetOff(bool off) { off_ = off; }
#endif

private:
    struct Joints {
        void* transform = nullptr;
        std::vector<void*> joints;
        std::vector<void*> parents;
    };
    struct Turned {
        void* joint;
        Quat local;
    };

    static void AfterAnimation();
    static void AfterRendering();
    void Turn();
    void Restore();
    bool Find(void* ctx, void* root);

    using Getter = void* (*)(void* ctx, void* self);
    using QuatGetter = void* (*)(void* out, void* ctx, void* self);
    using QuatSetter = void (*)(void* ctx, void* self, const void* value);

    profile::Arm profile_;
    Player* player_;
    Sights* sights_;
    std::vector<double> shares_;
    Getter getJoints_ = nullptr, jointName_ = nullptr, jointParent_ = nullptr;
    QuatGetter jointRotation_ = nullptr, jointLocalRotation_ = nullptr;
    QuatSetter setJointLocalRotation_ = nullptr;
    const rt::Type* jointType_ = nullptr;

    Joints own_;
    bool saidMissing_ = false;
    bool wanted_ = false;
    Quat want_{0, 0, 0, 1};
    // Given this frame, and what the animation had left.
    Quat given_{0, 0, 0, 1};
    std::vector<Turned> turned_;
    bool saidSights_ = false;
    bool off_ = false;
    // [light.arm.held], what it reads for the log, and what it said last.
    std::optional<Gate> held_;
    std::string heldBy_;
    bool saidEmpty_ = false;
    bool saidHeldUnread_ = false;
};

}  // namespace uht::re::arm
