// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

// The feature lines (feature_log.h) the backend writes once every part is in,
// worked out from what went in and why each part the profile asked for did not.
namespace uht::creation::features {

struct Outcome {
    // [reticle] or [reticle_display] moved the crosshair, or [hud_reticle] did.
    bool crosshairIn = false;
    bool hudReticleAsked = false;
    std::string hudReticleWhy;
    bool crosshairAsked = false;  // [reticle] or [reticle_display]
    std::string crosshairWhy;
    // Why [scope_reticle] did not go in; empty when it did or was not asked for.
    std::string scopeReticleWhy;
    bool followsAny = false;
    // A light follow found the player's light, or a follow turns nodes.
    bool lightFollowIn = false;
    std::string lightWhy;
    bool collisionNamed = false;
    bool collisionEnabled = false;
    bool leanIn = false;
    std::string leanWhy;
    bool zoom = false;
    std::string zoomWhy = "the profile turns zoom compensation off";
    bool adsIn = false;
    bool adsAsked = false;
    std::string adsAbsent;  // what [absent] ads says the game lacks
    std::string adsWhy;
    bool frameRateIn = false;
    bool timerNamed = false;
    bool frameRateUnlock = false;
    std::string frameRateWhy;
};

// `off` holds the reason for a feature that is off, and is empty for one on. `holds`
// marks a part the profile asked for that did not go in, which holds the head pose
// (aim_hold.h) rather than leaving it off.
struct Line {
    const char* name;
    std::optional<std::string> off;
    bool holds = false;
};

inline std::vector<Line> Lines(const Outcome& o) {
    std::vector<Line> out;
    if (!o.scopeReticleWhy.empty()) out.push_back({"crosshair", "a scope's overlay is not moved: " + o.scopeReticleWhy, true});
    else if (o.crosshairIn) out.push_back({"crosshair", std::nullopt});
    else if (o.hudReticleAsked) out.push_back({"crosshair", "the HUD reticle is not moved: " + o.hudReticleWhy, true});
    else if (!o.crosshairAsked) out.push_back({"crosshair", "no profile names the HUD crosshair to move onto the clean aim"});
    else out.push_back({"crosshair", o.crosshairWhy, true});

    if (!o.followsAny) out.push_back({"light-follow", "no profile has a light follow the head"});
    else if (o.lightFollowIn) out.push_back({"light-follow", std::nullopt});
    else out.push_back({"light-follow", o.lightWhy});

    if (!o.collisionNamed) out.push_back({"lean-collision", "no profile names the game's world pick, so a lean can go through walls"});
    else if (!o.collisionEnabled) out.push_back({"lean-collision", "the profile turns collision off"});
    else if (o.leanIn) out.push_back({"lean-collision", std::nullopt});
    else out.push_back({"lean-collision", o.leanWhy});

    if (o.zoom) out.push_back({"zoom", std::nullopt});
    else out.push_back({"zoom", o.zoomWhy});

    if (o.adsIn) out.push_back({"ads", std::nullopt});
    else if (!o.adsAsked) out.push_back({"ads", o.adsAbsent.empty() ? "no profile names an aiming test" : o.adsAbsent});
    else out.push_back({"ads", o.adsWhy});

    if (o.frameRateIn) out.push_back({"frame-rate", std::nullopt});
    else if (!o.timerNamed) out.push_back({"frame-rate", "no profile names the game's frame timer"});
    else if (!o.frameRateUnlock)
        out.push_back({"frame-rate", "FrameRateUnlock is off for this game, so its timer counts frames as the game has it"});
    else out.push_back({"frame-rate", o.frameRateWhy});
    return out;
}

}  // namespace uht::creation::features
