// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <set>
#include <vector>

#include "dti.h"
#include "image.h"
#include "mtf_math.h"
#include "pose_applier.h"
#include "profile.h"
#include "skeleton.h"
#include "state.h"
#include "swoop.h"

// [first_person]: the eye on a joint of the model the camera follows, the
// joints the profile hides there shrunk to nothing, and the flight between
// the game's camera and the eye when the player switches it.
namespace uht::mtf::view {

class FirstPerson {
public:
    // uCamera's eye, target and up offsets. Finds the classes and fields the
    // section needs, and installs [first_person.controls]. Throws naming what
    // the game does not have. `player` is the local player, 0 for player one:
    // the view of any other stays the game's, with no key and no controls, and
    // this only finds that player and their skeleton.
    FirstPerson(const image::Image& img, const dti::Registry& reg, const profile::FirstPerson& section, state::Singletons& singletons,
                std::uint32_t eyeAt, std::uint32_t targetAt, std::uint32_t upAt, int player = 0);

    // Where this frame is drawn from before the head pose: the eye while
    // first person is on and nothing holds the view, the camera flying
    // between the game's camera and the eye for a while after the player
    // switches it, else the game's camera, which a gate cuts back to at once.
    // `fovY` is the game's FOV high, and comes back the one to draw with;
    // whose that is is returned.
    uht::view::DrawnFov Frame(std::uintptr_t camera, bool held, Vec3& location, Rot& rotation, double& fovY);

    // The followed model's skeleton, found again when the camera follows
    // another or the one found no longer reads as joints (the model freed).
    const skeleton::Skeleton* SkeletonOf(std::uintptr_t camera);

    // The live player of the `follow` class the camera belongs to, by the
    // camera's own pointer to it; 0 when it holds none (a path's "player").
    std::uintptr_t Player(std::uintptr_t camera) { return CameraOwner(camera); }

    // Hands [first_person.controls] what the view drew this frame.
    void Publish(std::uintptr_t camera, bool posed) const;

    // Switches first person on or off. From the hotkey thread.
    void Toggle();

    const profile::FirstPerson& Section() const { return section_; }
    const std::set<std::uintptr_t>& JointVtables() const { return jointVtables_; }
    // Whether the view was drawn from the eye last frame, with no flight.
    bool FromEye() const { return fromEye_; }
    bool Flying() const { return flight_.Going() != uht::flight::Flight::Way::None; }

private:
    std::uintptr_t NearestFollowed(std::uintptr_t camera);
    std::uintptr_t CameraOwner(std::uintptr_t camera);
    bool DerivesFrom(std::uintptr_t object, std::uintptr_t dti) const;
    bool Eye(std::uintptr_t camera, const Rot& game, Vec3& eye);
    void HideHead(bool hidden);

    const dti::Registry* reg_;
    state::Singletons* singletons_;
    profile::FirstPerson section_;
    // uCamera's eye and target.
    std::uint32_t eyeAt_ = 0, targetAt_ = 0;
    std::atomic<bool> on_{false};
    std::uintptr_t cameraBaseDti_ = 0, modelDti_ = 0;
    // uCameraBase.mpTarget and uCoord.mPos.
    std::uint32_t mpTargetAt_ = 0, posAt_ = 0;
    // The profile's `follow` class, for a camera whose mpTarget holds no model.
    const dti::Class* follow_ = nullptr;
    std::uintptr_t followed_ = 0;
    // [first_person.controls] camera, the one class of camera that belongs to
    // a player; 0 without controls, when any may.
    std::uintptr_t playCameraDti_ = 0;
    // Where the camera holds the unit it belongs to, once found (0 before).
    std::uint32_t ownerAt_ = 0;
    // uCameraBase.mpParent, where the game registers it (0 where not).
    std::uint32_t parentAt_ = 0;
    bool saidOwnerAmbiguous_ = false;
    std::set<std::uintptr_t> jointVtables_;
    std::optional<skeleton::Skeleton> skeleton_;
    std::uintptr_t lookedAt_ = 0;
    // When the model looked at last held no skeleton, so it is looked at again a while after.
    double lookedAtMs_ = 0;
    // Each joint the profile hides or that is under one, with the hidden joint
    // it is shrunk about, for the skeleton whose joint array is hideOf_ (0:
    // not worked out yet; the parents may not read while the model loads).
    struct Shrunk {
        std::uint32_t joint = 0, about = 0;
    };
    std::vector<Shrunk> shrunk_;
    std::uintptr_t hideOf_ = 0;
    // When the joints to hide were last worked out, so a skeleton whose parents do not read is tried again only a while after.
    double hideTriedMs_ = -1e9;
    // Each world matrix written this frame, as the game left it and as written.
    struct Written {
        std::uintptr_t at = 0;
        std::array<float, 16> before{}, after{};
    };
    std::vector<Written> written_;
    bool headHidden_ = false, saidNoParents_ = false;
    // The eye joint's world matrix, its model and the model's joints, as Eye last found them.
    std::uintptr_t eyeMatrix_ = 0, eyeModel_ = 0, eyeJoints_ = 0;
    uht::flight::Flight flight_;
    bool fromEye_ = false, saidNoSkeleton_ = false, saidNoJoint_ = false, saidPlaces_ = false;
};

}  // namespace uht::mtf::view
