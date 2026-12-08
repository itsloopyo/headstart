// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <vector>

#include "engine.h"
#include "image.h"
#include "pose.h"
#include "profile.h"

// The two things carried.h moves for the draw, each with state of its own: the
// carried light (carried_light.cpp) and the character's head
// (carried_head.cpp). Each does nothing where the profile does not name it.
namespace uht::lithtech::carried {

void InstallLight(const Engine& engine, const Profile& profile, const std::vector<Module>& gameModules, double lightMultiplier);
void TurnLights(lt::Object camera, const lt::RigidTransform& clean, const lt::RigidTransform& drawn);
void RestoreLights();

void InstallHead(const Engine& engine, const Profile& profile);
// Before anything is put back after the draw: this thread renders the scene.
void NoteSceneThread();
void ApplyHead(const lt::RigidTransform& clean, const std::optional<pose::HeadPose>& head);
void RestoreHead();
void StandDownHead();

}  // namespace uht::lithtech::carried
