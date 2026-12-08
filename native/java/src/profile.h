// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <utility>
#include <vector>

#include "profile_shared.h"

// A JVM game's profile. Every Java game runs as javaw.exe or java.exe, so the
// profile is picked by [java] main, the main class the JVM was started with.
// Paths read the game through reflection: a root the profile defines, then
// fields and no-argument methods, as in "minecraft.level.players()".
namespace uht::java::profile {

using Gate = uht::profile::BasicGate<std::string>;

struct Head {
    bool enabled = true;
    double multiplier = 1.0;
    // The character's head turns only so far before it looks broken; the
    // shares Requiem settled (resident-evil-requiem-headtracking
    // src/camera/character_head.cpp).
    double yawLimitDeg = 80.0;
    double upLimitDeg = 50.0;
    double downLimitDeg = 45.0;
};

struct Profile : uht::profile::Shared<std::string> {
    std::vector<std::string> mains;
    // A class the running game loads, read from the main class's loader. A
    // build that ships no class by this name (an obfuscated Minecraft) is not
    // one this profile can drive.
    std::string probe;
    std::vector<std::pair<std::string, std::string>> roots;
    uht::profile::CollisionShared collision;
    uht::profile::ReticleShared reticle;
    Head head;
    std::string module;
    // The module's keys, lists joined with commas, in file order.
    std::vector<std::pair<std::string, std::string>> moduleKeys;
};

// A path is dotted names, each optionally "()", starting from a root.
std::string ParsePath(const std::string& text);

Profile Parse(const std::string& text, const std::string& source);

// The profile in `dir` whose [java] main names `mainClass`; throws when none
// does, and when it names eac or battleye in [game] anticheat
// (uht::profile::RefuseAntiCheat).
Profile Load(const std::wstring& dir, const std::string& mainClass);

}  // namespace uht::java::profile
