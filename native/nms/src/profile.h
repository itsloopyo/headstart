// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <set>
#include <string>

#include "profile_shared.h"

// A No Man's Sky profile. The backend finds the camera and the game's own
// state from its code (discovery.h); a gate's path names one of the values
// that state is read as (kValues), which the log says when it does not read.
namespace uht::nms::profile {

using Gate = uht::profile::BasicGate<std::string>;
using Profile = uht::profile::Shared<std::string>;

// in_play: 1 while the application state machine is in its play state
//   (cGcApplicationSimulationState; the title and a load are not).
// menu_open: 1 while an in-game menu page is up.
// other_players: how many other explorers are in the session.
inline const std::set<std::string> kValues = {"in_play", "menu_open", "other_players"};

// The [[follow]] component: the multi-tool's torch.
inline const std::string kTorch = "torch";

Profile Load(const std::wstring& dir, const std::wstring& exeName);

Profile Parse(const std::string& text, const std::string& source);

}  // namespace uht::nms::profile
