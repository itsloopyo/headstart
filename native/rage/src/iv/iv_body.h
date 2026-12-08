// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>

#include "iv_discovery.h"

// First person's body (the profile's [first_person] strafe_task). Left to
// itself the game turns the player to face wherever the stick points and runs
// him that way, so in first person left and right turn him and his body spins
// under the view. While the eye is drawn, the player's move task is held in
// the way it moves him while he aims instead: the stick is split into ahead
// and aside along his body and the game plays its own sidestep and walk-back,
// and the heading he turns to is the view's. Each of these is logged the first
// time it happens and not again. The game caps a strafe at a run,
// so a sprint straight ahead goes back to the game's own way of running, which
// is ahead along the view all the same. While the game asks for the strafe
// itself (the player aims), nothing is touched.
//
// The strafe turns on a bit of the ped's move blender that the walk never
// turns off. Read in the 1.2.0.59 code in the running game's memory, that bit is tested by the blender's
// own update (CPedMoveBlendOnFoot slots 1 and 19, the second cutting both
// ratios to 2 while it is set), by CTaskComplexPlayerOnFoot (RVA 0x66da70
// under its slots 19 and 20), by CPed slot 72 through RVA 0x5f1350, by the
// network object's sync (CNetObjPed) and by the AI's move tasks; no camera or
// weapon class turned up among the readers reached through the ped's blender
// pointer. Left on, the next walk would be blended by a blender that still
// takes itself to be strafing. So the hold has two ways out: the task's own
// update when the eye is no longer drawn, and the view's frame (Frame), which
// does not need the task to run: a vehicle, a ragdoll, a climb, death or a
// cutscene can stop the task with the bit on. Either way out turns the bit
// off if the hold's last update left it on and it is on still. The hold is
// only ever taken on an update the game did not ask to strafe in, so off is
// what the game's walk is owed; where the game itself turns the bit off after
// an aim was not found.
//
// Whether the task's update and the view's frame run on one thread is not
// known, so the hold's state is behind a lock and the game's own update runs
// outside it. If they are two threads, the frame's way out writes the
// blender's flags from a thread the game does not write them from.
//
// The follow camera (the profile's [first_person] follow_camera) is the other
// half. Read there too, CCamFollowPed's update (slot 4) takes its new
// heading and pitch from the line between where it stood last update and the
// player's pivot now, then adds the look input. A player who steps sideways
// therefore pans the view with no look input at all, and with his body held to
// the view he would walk a circle. While the eye is drawn, the position the
// camera remembers is moved by as much as the player's matrix moved since its
// last update, so a pivot that moves as his matrix does leaves that line's
// direction alone. Where the pivot comes from, and what else in the update
// reads the remembered position, were not followed. A warp the game makes
// inside kFreshMs moves the remembered position by the whole warp. The eye is
// drawn from the player's head, so where the game's camera stands is not seen.
namespace uht::rage::iv::body {

// Whether a strafe the stick drives at `ratio` (0 to 3, above 2 a sprint),
// which the blender took as `ahead` and `aside` (each cut to 2 either way), is
// a sprint straight ahead.
bool SprintsAhead(float ratio, float ahead, float aside);

// Whether a sprint goes on: the stick still asks for one (`ratio`) and the
// heading the game turned the player to is within reach of the view's
// (`offRadians` between them).
bool KeepsSprinting(float ratio, float offRadians);

// The game's update of the move task, as the detour is handed it.
using Update = bool(__fastcall*)(void* task, void* edx, void* ped);

class Hold {
public:
    // With no update of the player's move task for this long, the hold lets
    // go from the frame.
    static constexpr double kStoppedMs = 250.0;

    // `heading` gives the view's heading (radians, as the game keeps a ped's)
    // while the eye is drawn, and nothing otherwise. `nowMs` is a clock.
    Hold(const MoveTask& task, std::function<std::optional<float>()> heading, std::function<double()> nowMs);

    // One update of a move task: `player` says the ped is the local player's.
    bool Run(void* task, void* ped, bool player, Update game);

    // One frame of the view. Lets go when the eye is no longer drawn, or when
    // the task has not been updated for kStoppedMs.
    // `playerPed` is the local player's ped now, or null: a ped that is no
    // longer the player's is not touched.
    void Frame(void* playerPed);

private:
    bool Strafing(void* ped) const;
    void SetStrafing(void* ped, bool on) const;
    // After an update that moved the player under the hold: the sprint's hand-over and the heading.
    void Held(std::uint8_t* task, std::uint8_t* pedBytes, void* ped, float heading);
    // Ends the hold. With `ped`, the blender's strafing is turned off if the
    // hold's last update left it on and it is on still.
    void LetGo(void* ped, const char* why);

    MoveTask task_;
    std::function<std::optional<float>()> heading_;
    std::function<double()> nowMs_;
    std::mutex lock_;
    // The ped whose move task is held.
    void* held_ = nullptr;
    // The blender's strafing as the hold's last update left it.
    bool wrote_ = false;
    bool sprinting_ = false;
    double updatedMs_ = 0.0;
    bool toldSprint_ = false;
    bool toldHeld_ = false;
    bool toldLetGo_ = false;
};

// Keeps the follow camera's remembered position moving with the player.
class Follow {
public:
    // Longer than this since the camera's last update, and the player's move
    // since then is not one step of his.
    static constexpr double kFreshMs = 250.0;

    // `position` is the camera's remembered position (FollowCamera), `matrix`
    // the ped's matrix pointer (MoveTask).
    Follow(std::uint32_t position, std::uint32_t matrix);

    // Before the camera's update. `ped` is the player while the eye is drawn,
    // null otherwise.
    void Before(void* camera, void* ped, double nowMs);

private:
    std::uint32_t position_;
    std::uint32_t matrix_;
    void* camera_ = nullptr;
    void* ped_ = nullptr;
    float at_[3] = {};
    double ms_ = 0.0;
    bool told_ = false;
};

// Hooks the move task's update, and the follow camera's when `camera` is
// given. `playerPed` is iv_discovery.h FindPlayerPed's getter.
void Install(const MoveTask& task, const std::optional<FollowCamera>& camera, std::uintptr_t playerPed,
             std::function<std::optional<float>()> heading);

// One frame of the view, from the view's setter, after Install.
void Frame();

}  // namespace uht::rage::iv::body
