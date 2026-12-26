// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/camera/head_bones.h>
#include <cameraunlock/camera/viewmodel_fov.h>
#include <cameraunlock/unreal/ue_math.h>

#include "gun_hold.h"
#include "profile.h"
#include "ue3_reflection.h"

// What the head carries on the UE3 path, moved through reflected properties
// and the engine's own script natives, with no code found by its shape:
//
// - [head]: the character's head hangs from a bone of a skeletal mesh as one
//   of its Attachments (Outlast's Miles_head on Hero-Head of the body that
//   casts his shadow). Its RelativeRotation is turned so the head turns about
//   the bone's joint, in the bone's own frame, read from GetBoneQuaternion.
//   The mesh applies it when it next places its attachments, the next tick.
// - [[follow]]: a light the game places from its owner actor (Translation and,
//   for a spot light, Rotation, relative to the actor), turned with the head
//   about the eye by the player's LightMultiplier and placed there at once
//   through the owner's Actor.ForceUpdateComponents, so this frame's draw has
//   it. Its LightToWorld is read back after, and a light that did not land
//   where its Translation puts it is put back and left alone.
//
// Both keep what the game last set and put it back when no pose is on.
namespace uht::ue3carry {

namespace head_bones = ::cameraunlock::camera::head_bones;

namespace cu = ::cameraunlock::unreal;

// UE3 keeps a rotator as three int32 in 65536ths of a turn.
constexpr double kUnitsPerDegree = 65536.0 / 360.0;

using Units = std::array<std::int32_t, 3>;  // pitch, yaw, roll

inline cu::FQuat4d QuatOf(const Units& r) {
    return cu::QuatFromEulerDeg(r[0] / kUnitsPerDegree, r[1] / kUnitsPerDegree, r[2] / kUnitsPerDegree);
}

inline Units UnitsOf(const cu::FQuat4d& q) {
    const cu::FRotator r = cu::QuatToRotator(q);
    return {static_cast<std::int32_t>(std::lround(r.Pitch * kUnitsPerDegree)),
            static_cast<std::int32_t>(std::lround(r.Yaw * kUnitsPerDegree)),
            static_cast<std::int32_t>(std::lround(r.Roll * kUnitsPerDegree))};
}

// An attachment's place on its bone: relative location and rotation.
struct Hung {
    cu::FVector location{0, 0, 0};
    Units rotation{0, 0, 0};
};

// Where an attachment hung at `own` from a bone whose world rotation is `bone`
// goes so it turns by `worldTurn` about the bone's joint.
inline Hung Turned(const Hung& own, const cu::FQuat4d& bone, const cu::FQuat4d& worldTurn) {
    const cu::FQuat4d inBone = head_bones::InComponent(worldTurn, bone);
    return {cu::QuatRotateVec(inBone, own.location), UnitsOf(cu::QuatNormalized(cu::QuatMul(inBone, QuatOf(own.rotation))))};
}

// A look-at control's world target carried round the bone at `pivot` by the
// head's world turn: where the bone looks once its look is turned with the head.
inline cu::FVector LookTargetTurned(const cu::FVector& target, const cu::FVector& pivot, const cu::FQuat4d& worldTurn) {
    const cu::FVector arm = cu::QuatRotateVec(worldTurn, {target.X - pivot.X, target.Y - pivot.Y, target.Z - pivot.Z});
    return {pivot.X + arm.X, pivot.Y + arm.Y, pivot.Z + arm.Z};
}

// A bone turned in its own frame by a skel control's BoneRotation: the
// rotation that turns it by `worldTurn` on top of the game's `own`, given the
// bone's world rotation `bone` as last posed with the control at `now`.
inline Units ControlTurned(const Units& own, const Units& now, const cu::FQuat4d& bone, const cu::FQuat4d& worldTurn) {
    const cu::FQuat4d pre = cu::QuatNormalized(cu::QuatMul(bone, cu::QuatInv(QuatOf(now))));  // the bone before the control
    return UnitsOf(cu::QuatNormalized(cu::QuatMul(head_bones::InComponent(worldTurn, pre), QuatOf(own))));
}

// The bone's world rotation once posed with the control at `rotation`.
inline cu::FQuat4d ControlPosed(const Units& rotation, const Units& now, const cu::FQuat4d& bone) {
    const cu::FQuat4d pre = cu::QuatMul(bone, cu::QuatInv(QuatOf(now)));
    return cu::QuatNormalized(cu::QuatMul(pre, QuatOf(rotation)));
}

// A light's place relative to its owner actor; `rotation` only for a light
// that has one (a spot light).
struct Placed {
    cu::FVector translation{0, 0, 0};
    std::optional<Units> rotation;
};

// The owner actor's world place: a point p of the actor lands at
// Location + Rotation((p - PrePivot) * scale).
struct Owner {
    cu::FVector location{0, 0, 0};
    Units rotation{0, 0, 0};
    cu::FVector scale{1, 1, 1};  // DrawScale times DrawScale3D
    cu::FVector prePivot{0, 0, 0};
};

inline cu::FVector WorldOf(const Owner& owner, const cu::FVector& translation) {
    const cu::FVector scaled{(translation.X - owner.prePivot.X) * owner.scale.X, (translation.Y - owner.prePivot.Y) * owner.scale.Y,
                             (translation.Z - owner.prePivot.Z) * owner.scale.Z};
    const cu::FVector arm = cu::QuatRotateVec(QuatOf(owner.rotation), scaled);
    return {owner.location.X + arm.X, owner.location.Y + arm.Y, owner.location.Z + arm.Z};
}

// The light at `own` carried from the clean eye to the drawn one and turned by
// `turn` about it, back in its owner's frame.
inline Placed Carried(const Placed& own, const Owner& owner, const cu::FVector& cleanEye, const cu::FVector& drawnEye,
                      const cu::FQuat4d& turn) {
    const cu::FVector at = WorldOf(owner, own.translation);
    const cu::FVector arm = cu::QuatRotateVec(turn, {at.X - cleanEye.X, at.Y - cleanEye.Y, at.Z - cleanEye.Z});
    const cu::FVector to{drawnEye.X + arm.X - owner.location.X, drawnEye.Y + arm.Y - owner.location.Y,
                         drawnEye.Z + arm.Z - owner.location.Z};
    const cu::FQuat4d ownerQ = QuatOf(owner.rotation);
    const cu::FVector local = cu::QuatRotateVec(cu::QuatInv(ownerQ), to);
    Placed out;
    out.translation = {local.X / owner.scale.X + owner.prePivot.X, local.Y / owner.scale.Y + owner.prePivot.Y,
                       local.Z / owner.scale.Z + owner.prePivot.Z};
    if (own.rotation) {
        const cu::FQuat4d world = cu::QuatMul(ownerQ, QuatOf(*own.rotation));
        out.rotation = UnitsOf(cu::QuatNormalized(cu::QuatMul(cu::QuatInv(ownerQ), cu::QuatMul(turn, world))));
    }
    return out;
}

// The component `mesh` takes its bones from (its ParentAnimComponent), or 0.
// Such a mesh has no bone arrays of its own: Batman: Arkham City asserts
// (Array.h, index out of range) and stops when HideBoneByName is called on one,
// so no bone call is made on it.
std::uintptr_t BonesFrom(const ue3::Reflection& refl, std::uintptr_t mesh);

// A component hung from a bone of one of its owner actor's skeletal meshes, as
// an element of that mesh's Attachments (Colonial Marines' shoulder lamp, a
// DeferredSpotLightComponent on b_Root of the first-person arms).
struct Hanger {
    std::uintptr_t mesh = 0;
    std::string bone;
};
// The mesh and bone `component` hangs from, or empty with `why`.
std::optional<Hanger> HangerOf(const ue3::Reflection& refl, std::uintptr_t component, std::string& why);

// Calls `function` on `object` with a zeroed parameter block, filled in place.
using Invoke = std::function<void(std::uintptr_t object, std::uintptr_t function, std::uint8_t* params)>;

// Why a carrier left something to the game, kept for each thing it carries, so
// a reason that holds frame after frame is put into words when it changes, not
// every frame. A reason returned for a thing holds until the next reason for
// that same thing.
class Reasons {
public:
    // What a reason is for: the object carried, and with HeadTurner's `only`
    // the one component of those hung from the bone.
    using For = std::pair<std::uintptr_t, std::uintptr_t>;

    explicit Reasons(const ue3::Reflection& refl) : refl_(refl) {}

    static const std::string& None() { return kNone; }

    // The reason given at `site` for `at`, whose words hold `value` and name
    // `objects`; an object is told from a later one at its address by its
    // object index. `text` is called only when one of those changed.
    template <class Text, class... Objects>
    const std::string& Say(For at, int site, std::int64_t value, Text&& text, Objects... objects) {
        static_assert(sizeof...(Objects) <= kObjects, "a reason names at most kObjects objects");
        Key key{site, value, {}, {}};
        const std::uintptr_t named[] = {static_cast<std::uintptr_t>(objects)..., 0};
        for (std::size_t i = 0; i < sizeof...(Objects); ++i) {
            key.objects[i] = named[i];
            key.indices[i] = IndexOf(named[i]);
        }
        Said& s = said_[at];
        if (!s.key || !(*s.key == key)) {
            s.key = key;
            s.text = text();
        }
        return s.text;
    }

    // `why`, made by the caller, as the reason for `at`.
    const std::string& Keep(For at, std::string why) {
        Said& s = said_[at];
        s.key.reset();
        s.text = std::move(why);
        return s.text;
    }

    // Why class `cls` cannot be used for `kind` (`find` gives it, empty when it
    // can). A class's reflection does not change, so the refusal of a class in
    // the object array is worked out once, and holds while that class is still
    // the one at its address (a map's classes go with the map); one read off
    // something else is worked out each time, as the reason for `at`.
    template <class Find>
    const std::string& OfClass(For at, int kind, std::uintptr_t cls, Find&& find) {
        const auto k = std::make_pair(kind, cls);
        if (const auto it = classes_.find(k); it != classes_.end()) {
            if (it->second.first == IndexOf(cls) && InObjectArray(cls)) return it->second.second;
            classes_.erase(it);
        }
        std::string why = find();
        if (why.empty()) return kNone;
        if (!InObjectArray(cls)) return Keep(at, std::move(why));
        return classes_.emplace(k, std::make_pair(IndexOf(cls), std::move(why))).first->second.second;
    }

private:
    static constexpr std::size_t kObjects = 3;
    struct Key {
        int site = 0;
        std::int64_t value = 0;
        std::array<std::uintptr_t, kObjects> objects{};
        std::array<std::int32_t, kObjects> indices{};
        bool operator==(const Key& o) const {
            return site == o.site && value == o.value && objects == o.objects && indices == o.indices;
        }
    };
    struct Said {
        std::optional<Key> key;
        std::string text;
    };
    std::int32_t IndexOf(std::uintptr_t obj) const {
        return obj ? refl_.Mem().Or0<std::int32_t>(obj + refl_.Offsets().objectIndex) : -1;
    }
    bool InObjectArray(std::uintptr_t obj) const { return obj && refl_.Object(IndexOf(obj)) == obj; }

    static inline const std::string kNone;
    const ue3::Reflection& refl_;
    std::map<For, Said> said_;
    // By kind and class: the class's object index and why it is refused.
    std::map<std::pair<int, std::uintptr_t>, std::pair<std::int32_t, std::string>> classes_;
};

// [head] on UE3: the attachment on `bone` of the mesh is turned with the head.
class HeadTurner {
public:
    HeadTurner(const ue3::Reflection& refl, Invoke invoke, std::string bone, double multiplier);

    // Game thread, each drawn frame. `turn` is the head's turn in the world,
    // or nothing when no pose is on, which puts the game's own place back.
    // Empty when it turned or had nothing to do, otherwise why not, the same
    // reason again until it changes (a reference that holds until the next
    // Apply for the same mesh and `only`).
    // With `only`, just that one component of those hung from the bone turns.
    const std::string& Apply(std::uintptr_t mesh, const std::optional<cu::FQuat4d>& turn, std::uintptr_t only = 0);

    double Multiplier() const { return multiplier_; }

private:
    struct Layout {
        std::int32_t attachments = 0, elementSize = 0;
        std::int32_t component = 0, boneName = 0, location = 0, rotation = 0;
        std::uintptr_t getBoneQuaternion = 0;
        std::int32_t paramBone = 0, paramSpace = -1, paramReturn = 0, paramsSize = 0;
        std::uintptr_t matchRefBone = 0;
        std::int32_t matchBone = 0, matchReturn = 0, matchSize = 0;
    };
    std::string LayoutOf(std::uintptr_t cls, Layout& out);
    const std::string& HasBone(Reasons::For whose, std::uintptr_t mesh, const Layout& l);

    const ue3::Reflection& refl_;
    Invoke invoke_;
    std::string bone_;
    double multiplier_;
    std::int32_t boneName_ = -1;
    Reasons reasons_{refl_};
    std::unordered_map<std::uintptr_t, Layout> layouts_;  // by mesh class
    struct Kept {
        Hung own, written;
    };
    // By mesh, then by the attached component: Attachments moves its elements
    // when the game attaches or detaches anything else on the mesh.
    std::unordered_map<std::uintptr_t, std::unordered_map<std::uintptr_t, Kept>> kept_;
};

// [head] skel_control on UE3: a head that is a bone of the mesh, with nothing
// hung from it, turned through the SkelControlSingleBone the mesh's own anim
// tree has on the bone (Mirror's Edge's Neck sway on the body that casts
// Faith's shadow). Its BoneRotation, in the bone's own space, gets the head's
// turn on top of what the game set this tick, the mesh is posed again at once
// through ForceSkelUpdate so this frame's draw has it, and the game's own
// rotation goes straight back in the control. The bone's turn is read back
// after, and a control that does not turn it is left to the game.
//
// A SkelControlLookAt on the bone (Spec Ops: The Line's HeadLook on Walker's
// head) is turned instead through its world TargetLocation: the point the
// game has it look at is carried round the head bone by the head's turn, the
// mesh posed, and the whole control put back as the game left it. Its limit
// still holds the head within MaxAngle, but a turn past the limit is not let
// switch the control off (bDisableBeyondLimit is cleared for the pose).
class BoneTurner {
public:
    BoneTurner(const ue3::Reflection& refl, Invoke invoke, std::string bone, double multiplier);

    // As HeadTurner::Apply.
    const std::string& Apply(std::uintptr_t mesh, const std::optional<cu::FQuat4d>& turn);

    double Multiplier() const { return multiplier_; }

private:
    struct MeshLayout {
        std::int32_t animations = 0;
        std::uintptr_t getBoneQuaternion = 0, forceSkelUpdate = 0;
        std::int32_t paramBone = 0, paramSpace = 0, paramReturn = 0, paramsSize = 0, updateSize = 0;
        // GetBoneLocation, for a look-at control's pivot; 0 when the build has none.
        std::uintptr_t getBoneLocation = 0;
        std::int32_t locBone = 0, locSpace = -1, locReturn = 0, locSize = 0;
        std::string locWhy;  // why getBoneLocation is 0
    };
    struct LookAtLayout {
        std::int32_t target = 0, targetSpace = 0, strength = 0, disableBeyond = 0;
        std::uint32_t disableBeyondMask = 0;
        std::uint8_t worldSpace = 0;  // EBoneControlSpace's BCS_WorldSpace
    };
    struct TreeLayout {
        std::int32_t lists = 0, elementSize = 0, boneName = 0, controlHead = 0;
    };
    struct ControlLayout {
        std::int32_t applyRotation = 0, rotation = 0, space = 0, strength = 0;
        std::uint32_t applyRotationMask = 0;
        std::uint8_t boneSpace = 0;  // EBoneControlSpace's BCS_BoneSpace
    };
    enum { kMeshKind, kTreeKind, kControlKind, kLookAtKind };
    std::string MeshLayoutOf(std::uintptr_t cls, MeshLayout& out);
    std::string TreeLayoutOf(std::uintptr_t cls, TreeLayout& out);
    std::string ControlLayoutOf(std::uintptr_t cls, ControlLayout& out);
    std::string LookAtLayoutOf(std::uintptr_t cls, LookAtLayout& out);
    std::optional<cu::FVector> BoneAt(std::uintptr_t mesh, const MeshLayout& l) const;
    const std::string& ApplyLookAt(std::uintptr_t mesh, const MeshLayout& ml, std::uintptr_t control, std::int32_t meshIndex,
                                   std::int32_t controlIndex, const std::optional<cu::FQuat4d>& turn);
    std::optional<cu::FQuat4d> BoneQuat(std::uintptr_t mesh, const MeshLayout& l, std::uint8_t space) const;

    const ue3::Reflection& refl_;
    Invoke invoke_;
    std::string bone_;
    double multiplier_;
    std::int32_t boneName_ = -1;
    Reasons reasons_{refl_};
    std::unordered_map<std::uintptr_t, MeshLayout> meshes_;
    std::unordered_map<std::uintptr_t, TreeLayout> trees_;
    std::unordered_map<std::uintptr_t, ControlLayout> controls_;
    std::unordered_map<std::uintptr_t, LookAtLayout> lookAts_;
    // SkelControlBase, up a look-at control's class chain, by that class, once
    // found, with the class's object index: a class at the same address with
    // another index is another class.
    std::unordered_map<std::uintptr_t, std::pair<std::int32_t, std::uintptr_t>> controlBases_;
    // By control: the bone as this last posed it, and what it was posed with.
    struct Posed {
        std::uintptr_t mesh = 0;
        std::int32_t meshIndex = 0, controlIndex = 0;
        Units with{0, 0, 0};
        cu::FQuat4d landed{0, 0, 0, 1};
    };
    std::unordered_map<std::uintptr_t, Posed> posed_;
    // By control: frames running whose bone did not turn as asked.
    struct Miss {
        std::int32_t controlIndex = 0;
        int count = 0;
    };
    std::unordered_map<std::uintptr_t, Miss> misses_;
    // By control, for as long as it is on the same mesh.
    struct Refusal {
        std::uintptr_t mesh = 0;
        std::int32_t meshIndex = 0, controlIndex = 0;
        std::string why;
    };
    std::unordered_map<std::uintptr_t, Refusal> refused_;
};

// [[follow]] on UE3: lights placed from their owner actor.
class LightCarrier {
public:
    LightCarrier(const ue3::Reflection& refl, Invoke invoke);

    // Game thread, each drawn frame, for one light. With `turn` (the view's
    // turn, scaled by the multiplier) the light is set to move with the head
    // about the eye; without it the game's own place is set back. Place()
    // then places every light set this frame. Empty when set, otherwise why
    // not, the same words each frame for the same reason (a reference that
    // holds until the next Apply for the same light).
    const std::string& Apply(std::uintptr_t light, const std::optional<cu::FQuat4d>& turn, const cu::FVector& cleanEye,
                             const cu::FVector& drawnEye);

    // Places the lights Apply set this frame, one ForceUpdateComponents for
    // each owner, and checks each landed where it was set. What went wrong, by
    // light, for those that did not; Apply gives the same reason from then on.
    std::unordered_map<std::uintptr_t, std::string> Place();

    // Whether `light` is of a class placed from its owner (a Translation and a
    // LightToWorld): one that is not (Colonial Marines' DeferredSpotLight) is
    // turned on the bone it hangs from instead.
    bool PlacedFromOwner(std::uintptr_t light) {
        Layout l;
        const std::uintptr_t cls = refl_.Class(light);
        return reasons_.OfClass({light, 0}, kLayoutKind, cls, [&] { return LayoutOf(cls, l); }).empty();
    }

private:
    struct Layout {
        std::int32_t translation = 0, rotation = -1, lightToWorld = 0, owner = 0;
        std::int32_t attached = 0;
        std::uint32_t attachedMask = 0;
    };
    struct Updater {
        std::uintptr_t function = 0;
        std::int32_t paramTransformOnly = 0, paramsSize = 0;
        std::uint32_t transformOnlyMask = 0;
        std::int32_t deleteMe = 0;  // the actor's bDeleteMe
        std::uint32_t deleteMeMask = 0;
    };
    enum { kLayoutKind, kUpdaterKind };
    std::string LayoutOf(std::uintptr_t cls, Layout& out);
    std::string UpdaterOf(std::uintptr_t cls, Updater& out);
    // `actor`'s place, or nothing with the reason for `light` in `why`.
    std::optional<Owner> OwnerOf(std::uintptr_t light, std::uintptr_t actor, const std::string*& why);
    Placed Read(std::uintptr_t light, const Layout& l) const;
    void Write(std::uintptr_t light, const Layout& l, const Placed& p);
    cu::FVector Origin(std::uintptr_t light, const Layout& l) const;
    const std::string& Leave(std::uintptr_t light, const Layout& l, bool ours, const Placed& own, const std::string& why);

    const ue3::Reflection& refl_;
    Invoke invoke_;
    Reasons reasons_{refl_};
    std::unordered_map<std::uintptr_t, Layout> layouts_;    // by light class
    std::unordered_map<std::uintptr_t, Updater> updaters_;  // by owner class
    struct Kept {
        Placed own, written;
    };
    std::unordered_map<std::uintptr_t, Kept> kept_;
    struct Pending {
        std::uintptr_t light = 0, actor = 0;
        Layout layout;
        Placed own;
        cu::FVector before{0, 0, 0}, expected{0, 0, 0};  // LightToWorld's origin before, and where it should land
        bool restoring = false;
    };
    std::vector<Pending> pending_;
    // By light, for as long as it has the owner it was refused with.
    struct Refusal {
        std::uintptr_t owner = 0;
        std::string why;
    };
    std::unordered_map<std::uintptr_t, Refusal> refused_;
};

// The frame a component's Translation and Rotation are relative to: UE3's
// CachedParentToWorld, its owner's LocalToWorld or the bone it hangs from.
// Its three axes, each at the parent's scale, and its origin. The component's
// own LocalToWorld is no stand-in for it: a skeletal mesh puts its mesh's
// Origin and RotOrigin in front of its Rotation, so Blue Estate's arms are
// drawn turned -90 in yaw and 90 units down from the pawn they hang on with
// Translation and Rotation both zero (read in play, 2026-12-02).
struct ParentFrame {
    cu::FVector x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    cu::FVector origin{0, 0, 0};
};

// The parent's rotation, or nothing for axes that are not a scaled rotation
// (mirrored, sheared or zero).
inline std::optional<cu::FQuat4d> ParentRotation(const ParentFrame& p) {
    cu::FVector x{}, y{}, z{};
    if (!gun::Unit(p.x, x) || !gun::Unit(p.y, y) || !gun::Unit(p.z, z)) return std::nullopt;
    const cu::FVector c{x.Y * y.Z - x.Z * y.Y, x.Z * y.X - x.X * y.Z, x.X * y.Y - x.Y * y.X};
    if (gun::Dot(c, z) < 0.999 || std::fabs(gun::Dot(x, y)) > 1e-3 || std::fabs(gun::Dot(x, z)) > 1e-3 ||
        std::fabs(gun::Dot(y, z)) > 1e-3)
        return std::nullopt;
    return cu::QuatFromAxes(x, y, z);
}

// The relative rotation that turns the component by `worldTurn` in the world.
// UE3 draws it at parent * rel * own, `own` being what the component puts in
// front of its Rotation (a skeletal mesh's RotOrigin), so the turn goes in
// between parent and rel: rel' = inverse(parent) * worldTurn * parent * rel,
// whatever `own` is.
inline cu::FQuat4d RelativeTurned(const cu::FQuat4d& rel, const cu::FQuat4d& parent, const cu::FQuat4d& worldTurn) {
    return cu::QuatNormalized(cu::QuatMul(cu::QuatMul(cu::QuatMul(cu::QuatInv(parent), worldTurn), parent), rel));
}

// The change of a relative Translation that moves the component's origin by
// `worldMove` in the world. A Translation t lands at origin + t.X x + t.Y y +
// t.Z z of the parent's axes, plus what the component's own offsets add, which
// do not depend on t: one solve moves it exactly. Nothing for axes that span
// no volume.
inline std::optional<cu::FVector> RelativeMove(const ParentFrame& p, const cu::FVector& worldMove) {
    const auto cross = [](const cu::FVector& a, const cu::FVector& b) {
        return cu::FVector{a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X};
    };
    const double det = gun::Dot(p.x, cross(p.y, p.z));
    if (!(std::fabs(det) > 1e-9)) return std::nullopt;
    return cu::FVector{gun::Dot(worldMove, cross(p.y, p.z)) / det, gun::Dot(p.x, cross(worldMove, p.z)) / det,
                       gun::Dot(p.x, cross(p.y, worldMove)) / det};
}

// How far off, as an angle seen from the eye in degrees, a part's origin
// landed from where it was set. What the player sees of a miss is its angle:
// a unit at the arms' origin by the feet is a tenth of the screen distance a
// unit at the muzzle is.
inline double LandedOffDeg(const cu::FVector& eye, const cu::FVector& want, const cu::FVector& landed) {
    const cu::FVector a = gun::Sub(want, eye), b = gun::Sub(landed, eye);
    const cu::FVector c{a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X};
    return std::atan2(gun::Length(c), gun::Dot(a, b)) * 180.0 / 3.14159265358979323846;
}

// Within this, a part's origin counts as landed where it was set: about a
// pixel through a 60 degree projection 1280 pixels wide. Blue Estate's arms,
// read back from a float LocalToWorld 10^4 units from the world's origin,
// landed within 0.0002 degrees in play (2026-12-02).
constexpr double kLandedDeg = 0.05;
// Within this, a part's forward counts as turned as it was set. A Rotation
// is written in whole 65536ths of a turn, 0.0055 degrees each, and Blue
// Estate's arms read back up to 0.017 degrees off in play (2026-12-02).
constexpr double kTurnedDeg = 0.1;

// A weapon part's place as the game set it, from what is there now, what was
// written over it last, and the game's own place kept then. Each of the two
// is the game's again once the game has set it, so a game that sets only one
// each tick does not have the turn laid over the last frame's.
struct GameSet {
    cu::FVector translation{0, 0, 0};
    cu::FQuat4d rotation{0, 0, 0, 1};
    bool translationOurs = false, rotationOurs = false;
};
inline GameSet GameSetOf(const cu::FVector& nowT, const cu::FQuat4d& nowR, const cu::FVector& writtenT,
                         const cu::FQuat4d& writtenR, const cu::FVector& keptT, const cu::FQuat4d& keptR) {
    GameSet g;
    g.translationOurs = nowT.X == writtenT.X && nowT.Y == writtenT.Y && nowT.Z == writtenT.Z;
    g.rotationOurs = nowR.X == writtenR.X && nowR.Y == writtenR.Y && nowR.Z == writtenR.Z && nowR.W == writtenR.W;
    g.translation = g.translationOurs ? keptT : nowT;
    g.rotation = g.rotationOurs ? keptR : nowR;
    return g;
}

// How many times as wide, in half-angle tangent, the projection [weapon] parts
// are drawn through is as the world's, drawn at `tanH` by `tanV`. With
// fov_aspect the FOV's height is the one it has on that picture shape: Colonial
// Marines makes its foreground projection tan(FOV / 2) * 9 / 16 high and that
// times the picture's shape wide, while its world keeps the width (72 degrees)
// and loses height, so the two part on a wider screen. Both projections have
// the picture's shape, so one ratio serves both axes.
inline double WeaponRatio(const profile::Weapon& w, double fovDeg, double tanH, double tanV, double baseTanH) {
    if (!(w.fovAspect > 0)) return ::cameraunlock::camera::viewmodel::WeaponFovRatio(fovDeg, tanH, baseTanH, w.narrowsWithZoom);
    return std::tan(fovDeg * 0.5 * 3.14159265358979323846 / 180.0) / w.fovAspect / tanV;
}

// A mesh the game draws at a FOV of its own (UDK's FOV on a skeletal mesh
// component), and the mesh it is attached to, if any.
struct FovPart {
    std::uintptr_t component = 0;
    std::uintptr_t attachedTo = 0;
    double fov = 0;
};

// A mesh that is held at the world's FOV, which is 0 to the engine, and the
// one of its own that the game gave it.
struct OwnFov {
    std::uintptr_t component = 0;
    std::int32_t index = -1;
    float game = 0;
};

// Whether `now` is drawn at a FOV of its own and is new to `held`. One that is
// held gets the game's newest, and at 0 it says nothing of the game's.
inline bool TakeOwnFov(std::vector<OwnFov>& held, const OwnFov& now) {
    if (!(now.game > 0)) return false;
    const auto had = std::ranges::find(held, now.component, &OwnFov::component);
    if (had != held.end()) {
        *had = now;
        return false;
    }
    held.push_back(now);
    return true;
}

// The nearest part above `part`, however far up, that is drawn at a FOV of
// its own, or null.
inline const FovPart* FovCarrier(const std::vector<FovPart>& parts, const FovPart& part) {
    const auto find = [&](std::uintptr_t c) -> const FovPart* {
        for (const FovPart& p : parts)
            if (p.component == c) return &p;
        return nullptr;
    };
    const FovPart* at = &part;
    for (int depth = 0; depth < 16 && at && at->attachedTo; ++depth) {
        at = find(at->attachedTo);
        if (at && at->fov > 0) return at;
    }
    return nullptr;
}

// The parts drawn at a FOV of their own, each after the one that carries it,
// so a carrier is turned before what hangs from it.
inline std::vector<FovPart> CarriersFirst(const std::vector<FovPart>& parts) {
    std::vector<std::pair<int, FovPart>> deep;
    for (const FovPart& p : parts) {
        if (!(p.fov > 0)) continue;
        int depth = 0;
        for (const FovPart* by = FovCarrier(parts, p); by && depth < 16; by = FovCarrier(parts, *by)) ++depth;
        deep.emplace_back(depth, p);
    }
    std::stable_sort(deep.begin(), deep.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<FovPart> out;
    for (const auto& [depth, p] : deep) out.push_back(p);
    return out;
}

// A turn about the drawn eye and a move after it, in the world.
struct EyeTurn {
    cu::FQuat4d turn{0, 0, 0, 1};
    cu::FVector shift{0, 0, 0};
};

// What is left of `want` for a part that `done` has already carried, both
// about the same eye: a part hung from a carrier turned for another FOV than
// its own is turned by the difference.
inline EyeTurn Remaining(const EyeTurn& want, const EyeTurn& done) {
    const cu::FQuat4d d = cu::QuatNormalized(cu::QuatMul(want.turn, cu::QuatInv(done.turn)));
    return {d, gun::Sub(want.shift, cu::QuatRotateVec(d, done.shift))};
}

// Whether `t` moves nothing that is drawn: a part hung at its carrier's FOV.
inline bool Still(const EyeTurn& t) {
    return std::fabs(t.turn.W) > std::cos(1e-7) && gun::Length(t.shift) < 1e-4;
}

// The meshes in the Components of `actors` and what hangs from their skeletal
// meshes, however far down, each with the FOV it is drawn at (0 where it has
// none of its own) and the mesh it hangs from.
std::vector<FovPart> FovPartsOf(const ue3::Reflection& refl, const std::vector<std::uintptr_t>& actors);

// [weapon] on UE3: each part of the held weapon is turned for the draw about
// the drawn eye by core viewmodel::WeaponTurn. A part placed absolutely
// (AbsoluteTranslation and AbsoluteRotation) takes the turned world rotation
// through its QuatRotation (Colonial Marines' ViewModelSkeletalMeshComponent)
// or Rotation; a part placed relative to its owner or a bone takes the
// relative rotation that draws it so (RelativeTurned) in the frame its
// CachedParentToWorld holds. Its owner's ForceUpdateComponents places it at
// once, the origin its LocalToWorld lands at is read back and the Translation
// set so the turn is about the eye (RelativeMove in that frame, or the miss
// itself for an absolute part), and it is placed again. What lands is checked
// as seen from the eye (kLandedDeg, kTurnedDeg); a part that does not land
// where it was set is put back and left to the game. Without a turn the
// game's own place is put back. Putting it back at the end of the view call
// would undo it before the frame is drawn, so PutBack does it once the scene
// has gone to the renderer; where nothing calls PutBack, the turned place
// stands until the game places the part again, and a relative part the game
// does not place again is put back to the game's own values at the next Apply
// before it is turned from them. The shot leaves from the clean view, not the
// arms, so it is not moved.
class WeaponTurner {
public:
    WeaponTurner(const ue3::Reflection& refl, Invoke invoke);

    // Game thread, each drawn frame, for one part, turned by `turn` about
    // `drawnEye` and moved by `shift` (core viewmodel::WeaponLeanShift). Empty when turned
    // or put back, otherwise why not, the same words each frame for the same
    // reason. The reference holds until the next Apply.
    const std::string& Apply(std::uintptr_t part, const std::optional<cu::FQuat4d>& turn, const cu::FVector& drawnEye,
                             const cu::FVector& shift);

    // Game thread, once the frame's scene has gone to the renderer: every
    // part still where Apply turned it gets the game's own place back, so
    // nothing the game runs before the next draw reads the turn. Blue Estate
    // places its camera at the arms' BneCam bone, so arms left turned drag the
    // next frame's camera, and the aim with it, round by the turn.
    void PutBack();

#ifdef UHT_DEV_INPUT
    std::function<void(const std::string&)> trace;
#endif

private:
    struct Layout {
        std::int32_t translation = 0, quat = -1, rotation = -1, localToWorld = 0, owner = 0;
        std::int32_t parentToWorld = -1;  // CachedParentToWorld, where the build has one
    };
    struct Updater {
        std::uintptr_t function = 0;
        std::int32_t paramTransformOnly = 0, paramsSize = 0;
        std::uint32_t transformOnlyMask = 0;
        std::int32_t deleteMe = 0;
        std::uint32_t deleteMeMask = 0;
    };
    struct Place {
        cu::FVector translation{0, 0, 0};
        cu::FQuat4d rotation{0, 0, 0, 1};
    };
    enum { kLayoutKind, kUpdaterKind };
    std::string LayoutOf(std::uintptr_t cls, Layout& out);
    std::string UpdaterOf(std::uintptr_t cls, Updater& out);
    Place Read(std::uintptr_t part, const Layout& l) const;
    void Write(std::uintptr_t part, const Layout& l, const Place& p);
    cu::FVector Origin(std::uintptr_t part, const Layout& l) const;
    cu::FVector Forward(std::uintptr_t part, const Layout& l) const;
    ParentFrame Parent(std::uintptr_t part, const Layout& l) const;
    void Update(std::uintptr_t actor, const Updater& u);

    const ue3::Reflection& refl_;
    Invoke invoke_;
    std::unordered_map<std::uintptr_t, Layout> layouts_;    // by part class
    std::unordered_map<std::uintptr_t, Updater> updaters_;  // by owner class
    Reasons reasons_{refl_};
    struct AbsMasks {
        std::int32_t translation = 0;
        std::uint32_t translationMask = 0;
        std::int32_t rotation = 0;
        std::uint32_t rotationMask = 0;
    };
    std::unordered_map<std::uintptr_t, AbsMasks> absMasks_;  // by part class
    struct Kept {
        Place own, written;
        cu::FVector ownOrigin{0, 0, 0}, ownForward{1, 0, 0};
        Layout layout;
        std::uintptr_t actor = 0;
        Updater updater;
    };
    std::unordered_map<std::uintptr_t, Kept> kept_;
    // A part that did not land is left to the game for a while, then tried
    // again: one bad frame (a teleport between the two updates) does not end
    // the correction for the pawn's life.
    struct Refusal {
        std::uintptr_t owner = 0;
        std::string why;
        std::chrono::steady_clock::time_point at;
    };
    static constexpr std::chrono::seconds kRetry{5};
    std::unordered_map<std::uintptr_t, Refusal> refused_;
};

}  // namespace uht::ue3carry
