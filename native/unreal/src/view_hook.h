// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "config.h"
#include "discovery.h"
#include "pose_applier.h"
#include "trackers.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"

// The head pose goes into the render view and nowhere else. Every
// GetPlayerViewPoint implementation is detoured, and only the call made from a
// LocalPlayer function into a FMinimalViewInfo gets the pose written back; the
// gameplay callers (traces, spawns, AI, replication) keep the clean aim.
namespace uht::view {

// `discovery`, `code` and `trackers` must outlive the hook. Throws when the
// gates' engine fields or functions are missing or a detour cannot be made.
void Install(const ue::Discovery& discovery, const cameraunlock::memory::LoadedModule& code, Trackers& trackers, const Config& config,
             profile::Profile profile);

// Switches [first_person] on or off; any thread.
void ToggleFirstPerson();

#ifdef UHT_DEV_INPUT
// Dev builds: the folder CameraUnlockConsole.txt and CameraUnlockWatch.txt are read from.
// Called before Install, which starts the console before its detours go in.
void DevConsoleFrom(const std::wstring& dir);
#endif

}  // namespace uht::view
