// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_profile.h"

#include <stdexcept>

namespace uht::dunia::profile {
namespace {

Path Thing(const std::string& text) {
    if (text == "headlight") return Path::Headlight;
    if (text == "sights") return Path::Sights;
    if (text == "player_camera") return Path::PlayerCamera;
    if (text == "player_weapon") return Path::PlayerWeapon;
    if (text == "single_player") return Path::SinglePlayer;
    if (text == "pvp_round") return Path::PvpRound;
    if (text == "player_or_vehicle_camera") return Path::PlayerOrVehicleCamera;
    throw std::invalid_argument("'" + text +
                                "' is not something the Dunia backend finds; it finds \"headlight\", \"sights\", \"player_camera\", "
                                "\"player_or_vehicle_camera\", \"player_weapon\", \"single_player\" and \"pvp_round\"");
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    uht::profile::Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "dunia", uht::profile::PathRules<Path>{Thing, Thing}, p);
    using Gate = uht::profile::BasicGate<Path>;
    // One gate on play (the player's camera or weapon), and at most one more
    // on "single_player", which only the 32-bit builds read, or "pvp_round",
    // which only the 64-bit ones do.
    int play = 0, single = 0, pvp = 0;
    for (const Gate& g : p.gates) {
        if (g.path == Path::PvpRound) {
            if (g.kind != Gate::Kind::WhileTrue || !g.pvp || !g.unless.empty() || !g.unlessAny.empty() || g.unreadable != Gate::Unreadable::Block)
                r.Fail("a [[gate]] on \"pvp_round\" is while_true with pvp = true, and takes no unless and no unreadable");
            pvp += 1;
            continue;
        }
        if (g.kind != Gate::Kind::WhileFalse ||
            (g.path != Path::PlayerCamera && g.path != Path::PlayerOrVehicleCamera && g.path != Path::PlayerWeapon && g.path != Path::SinglePlayer) || !g.unless.empty() ||
            !g.unlessAny.empty() || g.unreadable != Gate::Unreadable::Block)
            r.Fail("a [[gate]] in a Dunia profile is while_true on \"pvp_round\", or while_false on \"player_camera\", "
                   "\"player_or_vehicle_camera\", \"player_weapon\" or \"single_player\", with no "
                   "unless and no unreadable");
        if (g.cutscene) r.Fail("a Dunia [[gate]] tells play from a menu or single player from online, so none is marked cutscene");
        (g.path == Path::SinglePlayer ? single : play) += 1;
    }
    if (play > 1 || single > 1)
        r.Fail("a Dunia profile has at most one [[gate]] on \"player_camera\", \"player_or_vehicle_camera\" or \"player_weapon\" and one on \"single_player\"");
    if (pvp > 1) r.Fail("a Dunia profile has at most one [[gate]] on \"pvp_round\"");
    if (pvp && !play) r.Fail("a Dunia profile's \"pvp_round\" [[gate]] comes with one on \"player_camera\" or \"player_or_vehicle_camera\"");
    if (single && !play) r.Fail("a Dunia profile's \"single_player\" [[gate]] comes with one on \"player_camera\" or \"player_weapon\"");
    if (p.ads && (p.ads->aiming.size() != 1 || p.ads->aiming.front() != Path::Sights))
        r.Fail("[ads] aiming in a Dunia profile is \"sights\", the sights state the camera reads");
    if (p.zoom.base) r.Fail("[zoom] base needs a path to game state, and Dunia profiles cannot name one yet");
    if (p.follows.size() > 1) r.Fail("the Dunia backend carries one [[follow]], the headlight, and the profile names more");
    if (!p.follows.empty() && p.follows.front().component != Path::Headlight) r.Fail("the Dunia backend's [[follow]] is the \"headlight\"");
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("reticle")) uht::profile::ReadReticle(r, *t, p.reticle.emplace());
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (auto found = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*found);
    Profile p;
    p.source = "engine defaults";
    return p;
}

}  // namespace uht::dunia::profile
