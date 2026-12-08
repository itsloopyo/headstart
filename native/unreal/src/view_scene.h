// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include "profile.h"
#include <cameraunlock/unreal/ue_call.h>
#include "ue_path.h"
#include <cameraunlock/unreal/ue_reflection.h>

// The live objects a render call's controller leads to, and the profile's
// paths read from them: what every part of the view hook asks the game.
namespace uht::view {

namespace cu = ::cameraunlock::unreal;

// A field of a live engine object the game thread owns.
template <class T>
T ReadAt(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}

// Whether a look made no more often than `everyMs` is due at `now`, by the time of the last
// look made: a call that comes too soon does not put the next look off.
inline bool LookDue(std::atomic<std::uint64_t>& lastLookMs, std::uint64_t now, std::uint64_t everyMs) {
    if (now - lastLookMs.load() < everyMs) return false;
    lastLookMs.store(now);
    return true;
}

// The PlayerController and PlayerCameraManager fields read every frame.
struct ControllerFields {
    std::int32_t pawn = 0;
    std::int32_t cameraManager = 0;
    std::int32_t viewTarget = 0;  // PlayerCameraManager.ViewTarget.Target
    std::int32_t cursorByte = 0;
    std::uint8_t cursorMask = 0;
};

// Throws when the build reflects none of what stands for a field.
ControllerFields FindControllerFields(const cu::Reflection& refl);

// What a profile path's root names, for one controller.
struct Roots {
    std::uintptr_t controller, pawn, manager, viewTarget;
};

inline const std::vector<std::string> kSceneComponent{"SceneComponent"};
inline const std::vector<std::string> kSkinnedMeshComponent{"SkinnedMeshComponent"};
inline const std::vector<std::string> kSkeletalMeshComponent{"SkeletalMeshComponent"};

// A number a path read, whichever way the engine keeps it.
inline double Number(const ue::Value& v) { return v.kind == ue::Value::Kind::Real ? v.real : static_cast<double>(v.i); }

// Calls a function through the build's ProcessEvent.
ue::PathReader::Invoke ProcessEventOf(const ue::Discovery& discovery);

// game_instance, game_mode and game_state are reached through the world's own
// pointers: `path` is rewritten to start from the world.
void RootAtWorld(ue::Path& path);
// Every path of `profile` the UE4 and UE5 hook reads, rewritten likewise.
void RootPathsAtWorld(profile::Profile& profile);

class Scene {
public:
    // `discovery` and `refl` must outlive the scene.
    Scene(const ue::Discovery& discovery, const cu::Reflection& refl, const ControllerFields& fields);

    const ControllerFields& Fields() const { return fields_; }
    ue::PathReader& Paths() { return paths_; }

    // The profile's [player] actor, read where the controller has no pawn.
    // `profile` must outlive the scene's use of it.
    void Use(const profile::Profile& profile) { playerActor_ = profile.playerActor ? &*profile.playerActor : nullptr; }
    // Game thread. The pawn is PlayerController.Pawn, else the [player] actor.
    Roots RootsOf(std::uintptr_t controller);
    // The world `controller` is in; 0 when its outer's outer is not one.
    std::uintptr_t WorldOf(std::uintptr_t controller) const;
    std::uintptr_t RootOf(const ue::Path& path, const Roots& roots) const;

    // Whether any class in `object`'s chain matches one of `patterns`.
    bool ClassMatches(std::uintptr_t object, const std::vector<std::string>& patterns) const;

    // Game thread. The value at the end of `path`; see ue::PathReader::Read.
    std::optional<ue::Value> Read(const ue::Path& path, const Roots& roots, std::string& why, bool* missing = nullptr);
    // Game thread. The object `path` reads when its class chain matches one of `classes`, else 0.
    std::uintptr_t ObjectOf(const ue::Path& path, const Roots& roots, const std::vector<std::string>& classes);
    // Game thread. Whether every path reads truthy; one that does not read is false.
    bool AllTruthy(const std::vector<ue::Path>& paths, const Roots& roots);
    bool AnyTruthy(const std::vector<ue::Path>& paths, const Roots& roots);

    // A called function's Vector return value, at the build's real size.
    cu::FVector ReturnedVector(const cu::ScriptFunction::Frame& frame) const;

    // False where the build does not reflect what tells local players apart;
    // every controller is then player one.
    bool TellsPlayersApart() const { return player_ >= 0 && localPlayers_ >= 0 && owningGameInstance_ >= 0; }
    // PlayerController.Player; negative where it is not reflected.
    std::int32_t PlayerField() const { return player_; }
    // The local player `controller` belongs to, by its place in the game
    // instance's LocalPlayers: 0 for player one, -1 when it is none of the
    // first Trackers::kMaxPlayers, kPlayerUnread when its local player or the
    // game instance cannot be read. Only where TellsPlayersApart.
    int LocalPlayerOf(std::uintptr_t controller) const;
    // A render call's player: player one where the controller's local player
    // or the game instance cannot be read, and -1 for one the game instance
    // does not list or lists past the last tracker, which takes no head pose.
    int PlayerOf(std::uintptr_t controller) const;
    // How many local players the game instance of `controller`'s world lists;
    // 0 where that does not read, is past kMostLocalPlayers, or the build does
    // not tell players apart, which first person takes as one player.
    std::int32_t LocalPlayerCount(std::uintptr_t controller) const;
    // `controller`'s local player, its class and path, and how many local
    // players the game instance lists, for the log.
    std::string LocalPlayerName(std::uintptr_t controller) const;

private:
    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    ControllerFields fields_;
    ue::PathReader paths_;
    const ue::Path* playerActor_ = nullptr;
    // PlayerController.Player, GameInstance.LocalPlayers and
    // World.OwningGameInstance, which say which local player a controller is.
    std::int32_t player_ = -1;
    std::int32_t localPlayers_ = -1;
    std::int32_t owningGameInstance_ = -1;
};

// More local players than an engine split screen lays out: a count past it is not a count.
constexpr std::int32_t kMostLocalPlayers = 8;

// LocalPlayerOf: the controller's local player or the game instance is not there to read.
constexpr int kPlayerUnread = -2;

// `local`'s place among the first `maxPlayers` of `localPlayers`, -1 for one
// that is not among them.
inline int PlayerAmong(std::uintptr_t local, const std::uintptr_t* localPlayers, std::int32_t count, int maxPlayers) {
    for (std::int32_t i = 0; i < count && i < maxPlayers; ++i)
        if (localPlayers[i] == local) return i;
    return -1;
}

// Milliseconds on the performance counter.
double NowMs();

}  // namespace uht::view
