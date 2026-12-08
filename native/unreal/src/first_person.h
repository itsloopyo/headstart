// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include "first_person_flight.h"
#include "profile.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// [first_person]: the view from the character's eyes, for a game that has no
// first-person camera. The game's own camera runs untouched; its result is
// replaced in the render call to GetPlayerViewPoint, before the head pose goes
// on, so collision, zoom and the crosshair work from the eye. The eye is the
// bone's socket location plus the profile's offset, laid on the view's yaw
// (and pitch, facing the camera), and the view faces the ControlRotation, the
// game camera's pitch and yaw ([first_person] facing = "camera"), or the way a
// module turns it (The Ascent's steering). The bone's turn is never read, so
// the head turned with the player's own ([head]) does not feed back.
namespace uht::first_person {

namespace cu = ::cameraunlock::unreal;

class Eye {
public:
    static constexpr int kPlayers = 4;

    // Throws when the build lacks a function or field this needs.
    Eye(const ue::Discovery& discovery, const cu::Reflection& refl, const profile::FirstPerson& section);

    // `controller`'s ControlRotation, level: the way the view faces unless a
    // module turns it.
    cu::FRotator ControlRotation(std::uintptr_t controller) const;

    // Game thread. The eye on `mesh`'s bone for a view facing `facing`; false
    // when the mesh has no such bone.
    bool Place(std::uintptr_t mesh, const cu::FRotator& facing, cu::FVector& location);

    // Game thread, once a frame for local player `player`: the bone on `mesh`
    // (0 when the body does not read) is hidden while `drawn`, and shown again
    // once it is not. A bone left hidden on a mesh that is no longer the body is
    // shown again while that mesh lives.
    void Hide(int player, std::uintptr_t mesh, bool drawn);

    // Game thread, once a frame for local player `player`: `components`
    // ([first_person] hide_components) are hidden (SetHiddenInGame), still
    // casting their shadows (SetCastHiddenShadow), while `drawn`, and set back
    // as the game had them once not, or once a component drops out of the list
    // while it lives. Not SetOwnerNoSee: a game drawing through a camera actor
    // of its own (Hogwarts Legacy's BP_ThirdPersonCameraStackActor_C, run h6)
    // has a view actor that owns none of the character's components.
    void HideComponents(int player, const std::vector<std::uintptr_t>& components, bool drawn);

private:
    struct Mesh {
        std::int32_t index = -1;         // its object index, so a new mesh at the same address is told apart
        std::vector<std::uint8_t> bone;  // the bone's FName, as the engine passes it; empty when it has none
    };
    struct Hidden {
        std::uintptr_t mesh = 0;
        std::int32_t index = -1;
        std::vector<std::uint8_t> bone;  // the FName it was hidden by
    };

    struct HiddenComponent {
        std::uintptr_t component = 0;
        std::int32_t index = -1;
        bool hiddenInGame = false;      // the game's, put back
        bool castHiddenShadow = false;  // the game's, put back
    };
    struct ComponentCalls {
        cu::ScriptFunction hiddenInGame, castHiddenShadow;
        std::int32_t hiddenInGameByte = 0, castHiddenShadowByte = 0;
        std::uint8_t hiddenInGameMask = 0, castHiddenShadowMask = 0;
        // Whether the build reflects bCastHiddenShadow, and whether it has
        // SetCastHiddenShadow to set it with; without the call the flag is
        // written before SetHiddenInGame, whose redraw picks it up.
        bool keepsShadow = false, shadowCall = false;
    };

    // The bone's FName on `mesh`, or null when it has none.
    const std::vector<std::uint8_t>* Bone(std::uintptr_t mesh);
    void Show(const Hidden& h);
    void Log(const std::string& line);

    const ue::Discovery& d_;
    profile::FirstPerson section_;
    cu::ScriptFunction numBones_, boneName_, socketLocation_, hideBone_, unhideBone_;
    std::int32_t controlRotation_ = 0;
    std::size_t real_ = 4;
    std::size_t nameSize_ = 8;
    std::uint8_t physBodyNone_ = 0;  // EPhysBodyOp's PBO_None
    std::unordered_map<std::uintptr_t, Mesh> meshes_;
    std::array<Hidden, kPlayers> hidden_{};
    std::optional<ComponentCalls> componentCalls_;  // only for a profile with hide_components
    std::array<std::vector<HiddenComponent>, kPlayers> hiddenComponents_{};
    std::string logged_;
};

}  // namespace uht::first_person
