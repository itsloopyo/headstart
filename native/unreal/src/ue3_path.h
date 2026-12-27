// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "profile.h"
#include "ue3_reflection.h"
#include "ue_path.h"

// Game profile paths ("controller.Pawn", "world_info.Game.m_pPauseMenu.bMovieIsOpen",
// "pawn.IsInPain()") walked through live UE3 objects by reflected name. A
// property step reads an object, struct, bool, byte, int, float or name
// property, or an array or string as its length; a call step runs a UFunction
// through ProcessEvent with its parameters zeroed and reads its ReturnValue or
// the named out parameter. Names resolve against the live object's class, so
// a game's subclass properties are found. UE3 has no searches by class, so
// "[Class]", "<Class>" and a "<Class>" root are refused.
namespace uht::ue3 {

// The roots a UE3 profile path may start from: camera_manager is
// PlayerController.PlayerCamera, world_info the WorldInfo the game plays in,
// game_mode its Game and game_state its GRI.
inline constexpr const char* kRoots[] = {"controller", "pawn", "camera_manager", "world_info", "game_mode", "game_state"};

// Throws std::invalid_argument when `path` uses a step UE3 does not read.
void CheckPath(const ue::Path& path);

// Throws std::runtime_error when the profile asks for something the UE3 path
// does not read: a root UE3 lacks, a search by class, a view_near gate, a
// widget reticle, a cursor exception, a cursor or view_target engine gate, a
// pinned yaw mode, a [[module]], a framed [[follow]], a zoom base, a trace
// channel, a [head] neck or online relay, or a call, a reticle, a [head] or a
// [[follow]] with no ProcessEvent to run it.
void CheckProfile(const profile::Profile& profile, bool canCall);

// Whether [reticle] traces its aim through the engine's line check, and cannot place the crosshair without it. A widget
// has only the distance of the aim from it.
bool TracesAim(const profile::Reticle& reticle);
// What the game goes without where the line check is not found, for `why`: the reason for each, empty for what the profile
// does not ask for.
struct Untraced {
    std::string collision, crosshair;
};
Untraced WithoutLineCheck(const profile::Profile& p, const std::string& why);

// `path` without its last step: what that step is taken on
// ("controller.myHUD.PostRender()" is "controller.myHUD"). `path` has a step.
ue::Path Holder(const ue::Path& path);

// LocalPlayerOf: the engine, the controller's Player or the engine's
// GamePlayers does not read.
inline constexpr int kPlayerUnread = -2;

// The live GameEngine, not a class default, with a GamePlayers array; 0 when
// none is loaded.
std::uintptr_t FindEngine(const Reflection& refl);

// Which local player `controller` is, by its Player's place in `engine`'s
// GamePlayers, as GameViewportClient's ConvertLocalPlayerToGamePlayerIndex
// tells it: 0 for player one, -1 for one not among the first `maxPlayers`,
// kPlayerUnread where a link does not read or GamePlayers is empty.
int LocalPlayerOf(const Reflection& refl, std::uintptr_t engine, std::uintptr_t controller, int maxPlayers);

class PathReader {
public:
    // Calls `function` on `object` with a zeroed parameter block, which it fills in place.
    using Invoke = std::function<void(std::uintptr_t object, std::uintptr_t function, std::uint8_t* params)>;

    // Puts `size` bytes at `at`. The default writes the process's own memory.
    using Store = std::function<void(std::uintptr_t at, const void* bytes, std::size_t size)>;
    static void StoreHere(std::uintptr_t at, const void* bytes, std::size_t size) {
        std::memcpy(reinterpret_cast<void*>(at), bytes, size);
    }

    PathReader(const Reflection& refl, Invoke invoke, Store store = &StoreHere)
        : refl_(refl), invoke_(std::move(invoke)), store_(std::move(store)) {}

    // The value at the end of `path`, walked from `root`. nullopt with `why`
    // when a link is null or a name does not resolve; `missing`, when given,
    // says it was a name.
    std::optional<ue::Value> Read(const ue::Path& path, std::uintptr_t root, std::string& why, bool* missing = nullptr);

    // Writes `value` to the bool, byte, int or float property at the end of
    // `path`, walked from `root` without calls, and reads it back. nullopt
    // with `why` when the walk fails, a step calls, the property is of
    // another type or `value` does not fit it.
    std::optional<ue::Value> Write(const ue::Path& path, std::uintptr_t root, double value, std::string& why);

private:
    std::optional<ue::Value> Walk(const ue::Path& path, std::uintptr_t root, std::string& why, bool* missing,
                                  const double* write);
    bool Put(const Property& p, std::uintptr_t at, double value, std::string& why) const;
    std::optional<ue::Value> ReadProperty(const Property& p, const cameraunlock::memory::Memory& values, std::uintptr_t at,
                                          std::string& why) const;
    std::optional<Property> Find(std::uintptr_t type, const ue::Path::Segment& seg);
    // A function the path may call, 0 with `why` (none, or no code in this build).
    std::uintptr_t Function(std::uintptr_t cls, const std::string& name, std::string& why);

    const Reflection& refl_;
    Invoke invoke_;
    Store store_;
    // By class and name: the class's object index, the function and why there is none.
    struct Found {
        std::int32_t index = 0;
        std::uintptr_t fn = 0;
        std::string why;
    };
    std::map<std::pair<std::uintptr_t, std::string>, Found> functions_;
};

}  // namespace uht::ue3
