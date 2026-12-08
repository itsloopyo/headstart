// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_body.h"

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "iv_game.h"

namespace uht::rage::iv::body {
namespace {

namespace log = ::cameraunlock::logging;

constexpr float kPi = 3.14159265358979f;
// The stick asks for a walk at 1, a run at 2 and a sprint at 3.
constexpr float kSprintRatio = 2.5f;
// A sprint starts with the stick within about 20 degrees of straight ahead
// (3 x sin 20 is 1.03 aside, with ahead cut to 2) and ends once the game turns
// the player more than 30 degrees off the view.
constexpr float kAheadAtLeast = 1.9f;
constexpr float kAsideAtMost = 1.0f;
constexpr float kSprintReach = 30.0f * kPi / 180.0f;
// A rage matrix keeps its position in its fourth row, as the camera matrices
// this backend reads do.
constexpr std::size_t kMatrixPosition = 12 * sizeof(float);

float Float(const void* at) {
    float v;
    std::memcpy(&v, at, sizeof(v));
    return v;
}

std::uintptr_t Pointer(const void* at) {
    std::uintptr_t v;
    std::memcpy(&v, at, sizeof(v));
    return v;
}

// The follow camera's update, bool __thiscall(camera), reached as __fastcall.
using CameraUpdate = bool(__fastcall*)(void* camera, void* edx);

struct State {
    Hold hold;
    std::uintptr_t playerPed;
    std::function<std::optional<float>()> heading;
    std::optional<Follow> follow;
    Update original = nullptr;
    CameraUpdate camera = nullptr;
};
State* g = nullptr;

bool __fastcall Detour(void* task, void*, void* ped) { return g->hold.Run(task, ped, ped == PlayerPed(g->playerPed), g->original); }

bool __fastcall CameraDetour(void* camera, void* edx) {
    g->follow->Before(camera, g->heading() ? PlayerPed(g->playerPed) : nullptr, static_cast<double>(GetTickCount64()));
    return g->camera(camera, edx);
}

}  // namespace

bool SprintsAhead(float ratio, float ahead, float aside) {
    return ratio > kSprintRatio && ahead >= kAheadAtLeast && std::fabs(aside) <= kAsideAtMost;
}

bool KeepsSprinting(float ratio, float offRadians) { return ratio > kSprintRatio && std::fabs(offRadians) <= kSprintReach; }

Hold::Hold(const MoveTask& task, std::function<std::optional<float>()> heading, std::function<double()> nowMs)
    : task_(task), heading_(std::move(heading)), nowMs_(std::move(nowMs)) {}

bool Hold::Strafing(void* ped) const {
    const auto* blender = reinterpret_cast<const std::uint8_t*>(Pointer(static_cast<const std::uint8_t*>(ped) + task_.blender));
    return (blender[task_.flags] & task_.strafing) != 0;
}

void Hold::SetStrafing(void* ped, bool on) const {
    reinterpret_cast<void(__fastcall*)(void*, void*, int)>(task_.setStrafing)(ped, nullptr, on ? 1 : 0);
}

void Hold::LetGo(void* ped, const char* why) {
    if (ped && wrote_ && Strafing(ped)) SetStrafing(ped, false);
    held_ = nullptr;
    sprinting_ = false;
    if (!toldLetGo_) {
        toldLetGo_ = true;
        log::Line("first person: the player's body is the game's again (%s)", why);
    }
}

bool Hold::Run(void* task, void* ped, bool player, Update game) {
    if (!player) return game(task, nullptr, ped);
    auto* t = static_cast<std::uint8_t*>(task);
    auto* p = static_cast<std::uint8_t*>(ped);
    const std::optional<float> heading = heading_();
    std::uint8_t strafed = 0, asked = 0;
    bool held = false, sprinting = false;
    {
        const std::lock_guard<std::mutex> guard(lock_);
        const bool gameStrafes = t[task_.asked] && t[task_.strafes];
        if (!heading || gameStrafes) {
            // While the game strafes him itself the bit is the game's, and is left as it is.
            if (held_ == ped) LetGo(gameStrafes ? nullptr : ped, gameStrafes ? "the game strafes him itself" : "the eye is not drawn");
        } else {
            if (held_ != ped) {
                wrote_ = Strafing(ped);
                sprinting_ = false;
                held_ = ped;
            }
            updatedMs_ = nowMs_();
            held = true;
            sprinting = sprinting_;
            if (!sprinting) {
                strafed = t[task_.strafes];
                asked = t[task_.asked];
                t[task_.strafes] = 1;
                t[task_.asked] = 1;
            }
        }
    }
    const bool result = game(task, nullptr, ped);
    if (!held) return result;
    const std::lock_guard<std::mutex> guard(lock_);
    // The update clears `asked` whenever it moves the player. Still set, it returned before it
    // did, and the task is put back as the game left it.
    if (!sprinting && t[task_.asked]) {
        t[task_.strafes] = strafed;
        t[task_.asked] = asked;
        return result;
    }
    if (held_ == ped)
        Held(t, p, ped, *heading);
    else if (!sprinting && Strafing(ped))
        // The frame let go while the game's update ran, and the strafe it was held in turned the bit on after.
        SetStrafing(ped, false);
    return result;
}

void Hold::Held(std::uint8_t* t, std::uint8_t* p, void* ped, float heading) {
    const float ratio = Float(t + task_.ratio);
    if (sprinting_) {
        if (!KeepsSprinting(ratio, std::remainder(Float(p + task_.desiredHeading) - heading, 2.0f * kPi))) sprinting_ = false;
    } else {
        const auto* b = reinterpret_cast<const std::uint8_t*>(Pointer(p + task_.blender));
        if (SprintsAhead(ratio, Float(b + task_.ahead), Float(b + task_.aside))) {
            sprinting_ = true;
            SetStrafing(ped, false);
            if (!toldSprint_) {
                toldSprint_ = true;
                log::Line("first person: a sprint straight ahead runs the game's own way, along the view");
            }
        }
    }
    wrote_ = Strafing(ped);
    std::memcpy(p + task_.desiredHeading, &heading, sizeof(float));
    if (!toldHeld_) {
        toldHeld_ = true;
        log::Line("first person: the player strafes and his body turns to the view");
    }
}

void Hold::Frame(void* playerPed) {
    const std::optional<float> heading = heading_();
    const std::lock_guard<std::mutex> guard(lock_);
    if (!held_) return;
    if (heading && nowMs_() - updatedMs_ <= kStoppedMs) return;
    LetGo(playerPed == held_ ? held_ : nullptr, heading ? "his move task stopped" : "the eye is not drawn");
}

Follow::Follow(std::uint32_t position, std::uint32_t matrix) : position_(position), matrix_(matrix) {}

void Follow::Before(void* camera, void* ped, double nowMs) {
    if (!ped) {
        ped_ = nullptr;
        return;
    }
    float at[3];
    std::memcpy(at, reinterpret_cast<const std::uint8_t*>(Pointer(static_cast<const std::uint8_t*>(ped) + matrix_)) + kMatrixPosition,
                sizeof(at));
    if (ped_ == ped && camera_ == camera && nowMs - ms_ <= kFreshMs) {
        auto* stood = static_cast<std::uint8_t*>(camera) + position_;
        float was[3];
        std::memcpy(was, stood, sizeof(was));
        for (int i = 0; i < 3; ++i) was[i] += at[i] - at_[i];
        std::memcpy(stood, was, sizeof(was));
        if (!told_) {
            told_ = true;
            log::Line("first person: the follow camera's remembered position is moved with the player while the eye is drawn");
        }
    }
    camera_ = camera;
    ped_ = ped;
    std::memcpy(at_, at, sizeof(at_));
    ms_ = nowMs;
}

void Install(const MoveTask& task, const std::optional<FollowCamera>& camera, std::uintptr_t playerPed,
             std::function<std::optional<float>()> heading) {
    g = new State{Hold(task, heading, [] { return static_cast<double>(GetTickCount64()); }), playerPed, heading};
    cameraunlock::hooks::InstallHookOrThrow(task.update, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g->original), "the player's move task");
    if (!camera) return;
    g->follow.emplace(camera->position, task.matrix);
    cameraunlock::hooks::InstallHookOrThrow(camera->update, reinterpret_cast<void*>(&CameraDetour), reinterpret_cast<void**>(&g->camera), "the follow camera's update");
}

void Frame() { g->hold.Frame(PlayerPed(g->playerPed)); }

}  // namespace uht::rage::iv::body
