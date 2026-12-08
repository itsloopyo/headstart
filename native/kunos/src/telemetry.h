// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

// The session state from the shared memory page the engine publishes for
// telemetry apps, "Local\acevo_pmf_graphics". The page opens with
// { int packetId; int status; }: 0 no session, 1 replay, 2 live, 3 paused. The
// engine makes it when a session starts. After assetto-corsa-evo-headtracking
// src/sim_state.cpp.
namespace uht::kunos::telemetry {

enum class Status { NoPage = -1, Off = 0, Replay = 1, Live = 2, Paused = 3, Other = 4 };

Status FromRaw(int raw);
const char* Name(Status s);

// Why the head pose is held off, or nothing when it applies. A replay is a
// view the player watches, so it tracks. Before the page exists the cameras
// this backend hooks have not computed (the fleet mod's hook first fires once
// a session is live), so a missing page holds nothing.
std::string HeldBy(Status s);

// Reads the page, mapping it on first use and retrying at most once a second
// until the engine has made it. The render thread.
Status Read();

}  // namespace uht::kunos::telemetry
