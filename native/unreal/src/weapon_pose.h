// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <Windows.h>

#include <cameraunlock/camera/head_bones.h>
#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include "profile.h"
#include "skeleton.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// [weapon] on UE4 and UE5 (weapon_fov.h): the held weapon turned about the
// drawn eye by core viewmodel::WeaponTurn, in its bones.
//
// The part is a skeletal mesh whose bones are turned in the pose the game's
// animation has just produced (skeleton.h), so the turn is in the mesh the
// game sends to be drawn, and everything attached to its bones (the gun on the
// hand, its sights and effects) goes with it. Turning the component instead
// does not hold in The Outer Worlds: the game puts the arms' relative place
// back every tick, and its camera hangs from the arms mesh, so a turned
// component turned the view too, and the view spun (2026-11-09). The bone the
// camera hangs from, `view_bone` (Camera_Anim_JNT there), and the bones above
// it keep the animation's place, so the game places its camera, and the aim,
// as if nothing had turned. Every other bone turns: the arms there hang under
// Camera_Bone_JNT, above the camera's bone. Where the mesh is the whole body
// (The Outer Worlds 2), `turn_bone` keeps the turn to the bones under it.
//
// The turn is worked out in the frame's render call and put on the next
// animation pass, in the mesh's own frame, so it goes with the body when the
// player turns.
namespace uht::weapon {

namespace head_bones = ::cameraunlock::camera::head_bones;

namespace cu = ::cameraunlock::unreal;

class Poser : public skeleton::Job {
public:
    // Throws when the build lacks a function or field this needs.
    Poser(const ue::Discovery& discovery, const cu::Reflection& refl, skeleton::Animator& animator,
          const profile::Weapon& weapon);

    // Game thread, once a frame in its render call: `part` turns by
    // `worldTurn` about `drawnEye` and moves by `shift` (core viewmodel::WeaponLeanShift)
    // from the next animation pass on; without a part or a turn, or with a
    // turn and a shift that move nothing, it is the game's. Whether a turn was asked for; `why` says why a part cannot be
    // turned.
    bool Want(std::uintptr_t part, const std::optional<cu::FQuat4d>& worldTurn, const cu::FVector& drawnEye,
              const cu::FVector& shift, std::string& why);

    // The scalar `parameter` of `part`'s first material, a
    // MaterialInstanceDynamic; nothing with `why` set when it does not read.
    std::optional<double> MaterialScalar(std::uintptr_t part, const std::string& parameter, std::string& why);

    bool Wants(std::uintptr_t mesh) override;
    void Pose(const skeleton::Skeleton& s, std::uintptr_t anim, const head_bones::Xf& meshToWorld, std::vector<head_bones::Xf>& pose,
              std::vector<bool>& moved) override;

private:
    // The scalar parameters set on `material` and the instances above it,
    // with their values, for a parameter that does not read.
    std::string ScalarNames(std::uintptr_t material) const;
    // `parameter` as the FName the engine takes it by.
    const std::vector<std::uint8_t>& NameOf(const std::string& parameter);

    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    profile::Weapon profile_;
    cu::ScriptFunction getLocation_, getRotation_, getScale_;
    cu::ScriptFunction getMaterial_, getScalar_, stringToName_;
    std::uintptr_t stringLibrary_ = 0;
    std::uintptr_t dynamicClass_ = 0;
    std::size_t real_ = 4;
    std::unordered_map<std::string, std::vector<std::uint8_t>> names_;
    // By address, with the object index it had.
    std::unordered_map<std::uintptr_t, std::pair<std::int32_t, std::string>> scalarNames_;

    // The part's turn about the drawn eye, in the part's own frame, as a
    // transform of its component space; no mesh when it is the game's.
    SRWLOCK lock_ = SRWLOCK_INIT;
    std::uintptr_t wantMesh_ = 0;
    head_bones::Xf want_;
    std::uint64_t wantMs_ = 0;

    // The last mesh posed, by address, object index and bone count; `said_`
    // once its first turn is logged.
    std::uintptr_t saidMesh_ = 0;
    std::int32_t saidIndex_ = -1;
    int saidBones_ = 0;
    bool said_ = false;
};

}  // namespace uht::weapon
