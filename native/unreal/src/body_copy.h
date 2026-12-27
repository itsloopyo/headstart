// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "body_copy_flag.h"
#include "body_copy_tries.h"
#include "discovery.h"
#include "player_hidden.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// [first_person] spare_bone: for a character that is one mesh, head and all.
// Hiding the head bone on that mesh takes the head out of every view, its
// shadow and mirrors. Instead the mesh stays whole and goes on the player's own
// list of what that player does not see (PlayerHidden; by bOwnerNoSee on a build
// that has no such list), and that player alone sees a copy without its head,
// which casts no shadow. The copy is a
// SkeletalMeshActor owned by the pawn, attached to the mesh and following its
// pose, so it is drawn in the pose the mesh is drawn in. Its head bones are
// mapped to the profile's spare bone, which is hidden on the mesh
// (body_copy_map.h).
//
// A second copy, head and all, is kept out of every view and casts the shadow
// the player sees, by bCastHiddenShadow. The mesh cannot: with that flag on it,
// pieces of shadow flickered on the ground in its player's view in a quarter of
// the frames (A Way Out, 2026-12-21).
//
// The mesh is taken out of its shadow group (bLightAttachmentsAsGroup) while it
// has copies. In a group the parent decides the shadow of all that is attached
// to it, and this parent is hidden, so the second copy cast none. What the mesh
// carries then casts its own shadow, and something picked up meanwhile goes on
// doing so until the engine next adds it to the scene.
//
// Casting no shadow in its own player's view, the mesh is drawn only for the
// others. One that moves its bones only while it is drawn (its
// MeshComponentUpdateFlag; A Way Out's always moves them) would stop, and the
// copies with it.
namespace uht::first_person {

namespace cu = ::cameraunlock::unreal;

class BodyCopy {
public:
    static constexpr int kPlayers = 4;

    // Throws when the build lacks a function or field this needs.
    BodyCopy(const ue::Discovery& discovery, const cu::Reflection& refl, std::string head, std::string spare);

    // Game thread, once a frame for local player `player`: while `atEye`,
    // `controller`'s player sees the copy of `mesh`, `pawn`'s body, in its
    // place. True while that holds; false once it does not, with everything put
    // back as the game had it. `viewTarget` is what the player's view is of.
    bool Update(int player, std::uintptr_t controller, std::uintptr_t pawn, std::uintptr_t mesh, std::uintptr_t viewTarget, bool atEye);

private:
    struct Ref {
        std::uintptr_t object = 0;
        std::int32_t index = -1;
    };
    struct Double {
        Ref actor, component;
    };
    struct Copy {
        Ref controller, pawn, mesh;
        Double seen;    // the one its player sees, without the head
        Double shadow;  // the one that casts the shadow in that player's view
        std::uintptr_t asset = 0;  // the SkeletalMesh both have
        std::vector<std::uintptr_t> materials;
        std::vector<std::uint8_t> spare;  // the spare bone's FName, hidden on the mesh
        std::vector<std::int32_t> map;
        std::size_t mapAt = 0;  // the map's array, from the seen one's component
        bool hidden = false;
        bool listed = false;
        bool casts = false;  // the shadow copy does
        bool group = false;  // the mesh's bLightAttachmentsAsGroup as the game had it
        std::optional<std::int32_t> lod;  // the mesh's ForcedLodModel as the game had it, once set here
    };

    static Ref RefTo(std::uintptr_t object);
    bool Live(const Ref& r) const;
    bool Stands(const Double& d, std::uintptr_t asset) const;
    static void Switch(const cu::ScriptFunction& fn, const char* param, std::uintptr_t object, bool on);
    // A copy of `mesh` that casts no shadow, attached to it and in its pose.
    bool Spawn(Double& out, std::uintptr_t pawn, std::uintptr_t mesh, std::uintptr_t asset, std::string& why);
    bool Make(Copy& c, std::uintptr_t controller, std::uintptr_t pawn, std::uintptr_t mesh, std::string& why);
    bool MapHead(Copy& c, std::string& why);
    // The mesh's materials and whether it shows, taken on by both copies, and
    // the mesh held at full detail.
    void Follow(Copy& c);
    // The head bones mapped to the spare one, again where the engine has made
    // the map anew; false when the array no longer has an entry a bone.
    bool KeepMap(const Copy& c) const;
    // The mesh out of its player's own view; false, with `why`, where it cannot be.
    bool HideBody(const Copy& c, std::string& why);
    void ShowBody(const Copy& c);
    // bLightAttachmentsAsGroup on `mesh`, and the mesh redrawn with it.
    void Group(std::uintptr_t mesh, bool on) const;
    std::int32_t ForcedLod(std::uintptr_t mesh) const;
    void ForceLod(std::uintptr_t mesh, std::int32_t lod) const;
    void Remove(Copy& c);
    std::vector<std::uintptr_t> Materials(std::uintptr_t mesh) const;
    // The bones' FNames, names and parents of `mesh`; false when it has none.
    bool ReadBones(std::uintptr_t mesh, std::vector<std::vector<std::uint8_t>>& fnames, std::vector<std::string>& names,
                   std::vector<int>& parents);

    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    std::string head_, spare_;
    // Without the list, on a build before it, the mesh is kept from its owner instead: the view of a player whose view
    // is drawn from the pawn, which ABZU's is at the eye.
    std::optional<PlayerHidden> playerHidden_;
    cu::ScriptFunction beginSpawn_, finishSpawn_, setReplicates_, enableCollision_;
    cu::ScriptFunction setMesh_, setMaster_, forceLod_, attach_, castShadow_, onlyOwnerSee_, ownerNoSee_, setMaterial_, isVisible_, hiddenInGame_;
    cu::ScriptFunction numBones_, boneName_, parentBone_, hideBone_, unhideBone_;
    std::uintptr_t destroy_ = 0;  // Actor:K2_DestroyActor, which takes nothing
    std::uintptr_t statics_ = 0, actorClass_ = 0, componentClass_ = 0;
    std::size_t component_ = 0;  // SkeletalMeshActor.SkeletalMeshComponent
    std::size_t asset_ = 0;      // SkinnedMeshComponent.SkeletalMesh
    std::size_t materials_ = 0;  // MeshComponent.OverrideMaterials
    std::size_t forcedLod_ = 0;  // SkinnedMeshComponent.ForcedLodModel
    std::size_t nameSize_ = 8;
    Flag casts_, castsHidden_, groups_, actorHidden_, ownerNoSees_;
    std::uint8_t physBodyNone_ = 0;
    std::array<std::optional<Copy>, kPlayers> copies_{};
    std::array<CopyTries, kPlayers> tries_{};
};

}  // namespace uht::first_person
