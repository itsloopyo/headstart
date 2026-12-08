// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "discovery.h"
#include "profile.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// [[hide_while_turned]]: bones of a skeletal mesh, and static meshes attached
// to it, hidden while the head pose turns the drawn view more than beyond_deg
// to the side of the clean one. For first-person arms built to be seen from straight ahead (Halo:
// Campaign Evolved's, open behind the shoulders), which a turned head would
// otherwise look into. Only what the game had showing is hidden, and only that
// is shown again, so the game's own hiding is left to the game.
namespace uht::hide_while_turned {

namespace cu = ::cameraunlock::unreal;

// The parts come back once the turn is this much under beyond_deg, so tracker
// noise at the threshold does not flicker them.
constexpr double kShowMarginDeg = 2.0;

class Hider {
public:
    static constexpr int kPlayers = 4;

    // Throws when the build lacks a function or field this needs.
    Hider(const ue::Discovery& discovery, const cu::Reflection& refl, const profile::HideWhileTurned& section);

    // Game thread, once a frame for local player `player`. `mesh` is the
    // section's mesh this frame, 0 when its path does not read; `posed` says a
    // head pose is drawn; `turnedDeg` is how far the drawn view's forward is
    // turned to the side of the clean view's. Parts left hidden on a mesh the
    // path no longer reads are shown again while that mesh lives.
    void Frame(int player, std::uintptr_t mesh, bool posed, double turnedDeg);
    const ue::Path& Mesh() const { return section_.mesh; }

private:
    using Name = std::vector<std::uint8_t>;  // an FName, as the engine passes it
    struct Hidden {
        std::uintptr_t mesh = 0;
        std::int32_t index = -1;                // the mesh's object index, so a new mesh at the same address is told apart
        std::vector<Name> bones;                // the bones this hid, each showing before
        std::vector<std::uintptr_t> attached;  // the components this hid, each showing before
    };

    const std::vector<Name>& Bones(std::uintptr_t mesh, std::int32_t index);
    // The mesh's attached static mesh components whose asset matches a pattern.
    std::vector<std::uintptr_t> Attached(std::uintptr_t mesh) const;
    bool Alive(std::uintptr_t mesh, std::int32_t index) const;
    bool HiddenInGame(std::uintptr_t component) const;
    void SetHiddenInGame(std::uintptr_t component, bool hidden);
    void Hide(Hidden& h);
    void Show(const Hidden& h);
    void Log(const std::string& line);

    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    profile::HideWhileTurned section_;
    cu::ScriptFunction numBones_, boneName_, isBoneHidden_, hideBone_, unhideBone_, setHiddenInGame_;
    std::uintptr_t staticMeshComponent_ = 0;
    std::int32_t attachChildren_ = 0, staticMesh_ = 0, hiddenInGameByte_ = 0;
    std::uint8_t hiddenInGameMask_ = 0;
    std::size_t nameSize_ = 8;
    std::uint8_t physBodyNone_ = 0;  // EPhysBodyOp's PBO_None
    std::unordered_map<std::uintptr_t, std::pair<std::int32_t, std::vector<Name>>> meshes_;
    std::array<Hidden, kPlayers> hidden_{};
    std::uintptr_t loggedHide_ = 0, loggedShow_ = 0;
    std::string logged_;
};

}  // namespace uht::hide_while_turned
