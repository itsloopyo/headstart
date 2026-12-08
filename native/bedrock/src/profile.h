// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "profile_shared.h"

// Minecraft: Bedrock Edition's profile. Discovery finds the camera, the
// crosshair and the session state in the running executable, so a profile only
// switches the engine's own behaviour; Bedrock names nothing by path, so any
// shared section that takes one throws at load.
namespace uht::bedrock::profile {

// The engine's gates, each on unless the profile turns it off.
struct Gates {
    // The OS cursor is showing: Bedrock releases it for every screen with
    // something to click (pause, inventory, chat).
    bool menu = true;
};

struct Reticle : uht::profile::ReticleShared {
    bool enabled = true;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    Gates gates;
    uht::profile::CollisionShared collision;
    Reticle reticle;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe or also_exe
// names `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::bedrock::profile
