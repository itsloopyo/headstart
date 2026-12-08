// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"

// A Saber game's profile: what discovery cannot find in the executable. The
// shared sections are read by native/common; Saber reads no reflected paths
// from the game, so any section that names one throws at load.
namespace uht::saber::profile {

// The engine's own gates, each on unless the profile turns it off. There is no
// multiplayer gate: these are driving games played from a seat, which the fleet
// runs in every online mode (doctrine, "On in co-op and PvE, off in PvP").
struct Gates {
    bool menu = true;     // a menu, a dialog, the map or photo mode is up
    bool loading = true;  // a level is loading (gs; combine's loading screen is a dialog)
};

// gs: the sound state the game sets when its menus open and close. The menu
// gate passes only while `group` holds `closed`. Wwise names, hashed as Wwise does.
struct MenuSound {
    std::string group;
    std::string closed;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    Gates gates;
    std::optional<MenuSound> menuSound;
    // combine: dialog classes that stay up through play, so their being open
    // does not hold the pose off (MudRunner's chat is alive for the whole level).
    std::vector<std::string> dialogsPass;
    // combine on Direct3D 9: draw what is behind the truck in its side mirrors,
    // from where the head is. Off unless the profile turns it on, since it
    // reads MudRunner's truck model layout.
    bool mirrors = false;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe or also_exe
// names `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::saber::profile
