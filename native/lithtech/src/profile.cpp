// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <cctype>
#include <stdexcept>
#include <string>

namespace uht::lithtech {
namespace {

bool Identifier(const std::string& s) {
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0]))) return false;
    for (const char c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
    return true;
}

// `prefix` then dot-separated identifiers: _root.HUD.HUDContainer.retHolder.
bool ActionScriptPath(const std::string& s, const std::string& prefix) {
    if (s.rfind(prefix, 0) != 0 || s.size() == prefix.size()) return false;
    std::size_t from = prefix.size();
    for (;;) {
        const std::size_t dot = s.find('.', from);
        if (!Identifier(s.substr(from, dot == std::string::npos ? std::string::npos : dot - from))) return false;
        if (dot == std::string::npos) return true;
        from = dot + 1;
    }
}

const profile::PathRules<Path> kRules{
    [](const std::string& text) { return ParsePath(text); },
    [](const std::string& text) -> Path {
        throw std::invalid_argument("path '" + text + "' names a root alone; LithTech has no class gate");
    },
};

}  // namespace

Path ParsePath(const std::string& text) {
    const std::size_t dot = text.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == text.size())
        throw std::invalid_argument("path '" + text + "' is not <root>.<name>");
    Path p;
    p.text = text;
    p.name = text.substr(dot + 1);
    const std::string root = text.substr(0, dot);
    if (root == "console") {
        if (!Identifier(p.name)) throw std::invalid_argument("path '" + text + "' names no console variable");
        p.root = Path::Root::Console;
    } else if (root == "light") {
        if (p.name != "carried") throw std::invalid_argument("path '" + text + "': the only light is light.carried");
        p.root = Path::Root::Light;
    } else if (root == "flash") {
        if (!ActionScriptPath(p.name, "_root.") && !ActionScriptPath(p.name, "_global."))
            throw std::invalid_argument("path '" + text + "' is not flash._root.<path> or flash._global.<name>");
        p.root = Path::Root::Flash;
    } else if (root == "engine") {
        if (p.name != "game_mode") throw std::invalid_argument("path '" + text + "': the engine value read is engine.game_mode");
        p.root = Path::Root::Engine;
    } else if (root == "view") {
        if (p.name != "zoomed") throw std::invalid_argument("path '" + text + "': the view value read is view.zoomed");
        p.root = Path::Root::View;
    } else {
        throw std::invalid_argument("path '" + text + "' starts from '" + root + "', which is not console, light, flash, engine or view");
    }
    return p;
}

Profile Parse(const std::string& text, const std::string& source) {
    profile::Reader r(text, source);
    Profile p;
    profile::ReadShared(r, "lithtech", kRules, p);
    using Kind = profile::BasicGate<Path>::Kind;
    // What a gate, [ads] or [zoom] reads: a console variable, a value of the
    // HUD movie when [flash] reaches one, the engine's game mode, or whether
    // the view is zoomed.
    const auto readable = [&](const Path& path, const std::string& what) {
        if (path.root != Path::Root::Light) return;
        r.Fail(what + " reads a console variable, a HUD movie value, engine.game_mode or view.zoomed, not " + path.text);
    };
    for (const auto& g : p.gates) {
        if (g.unreadable == profile::BasicGate<Path>::Unreadable::PassIfMissing)
            r.Fail("unreadable = \"pass_if_missing\" has no meaning here: a LithTech path does not tell a missing name from a null link; use block or pass");
        if (g.kind == Kind::Class || g.kind == Kind::ViewNear)
            r.Fail("LithTech has no " + std::string(g.kind == Kind::Class ? "class" : "view_near") +
                   " gate; the player-view gate in [gates] holds the pose off away from the player (" + g.reason + ")");
        readable(g.path, "a gate");
        for (const Path& u : g.unless) readable(u, "unless");
        for (const Path& u : g.unlessAny) readable(u, "unless_any");
    }
    if (p.ads)
        for (const Path& a : p.ads->aiming) readable(a, "[ads] aiming");
    if (p.zoom.base) {
        readable(*p.zoom.base, "[zoom] base");
        if (p.zoom.base->root == Path::Root::View) r.Fail("[zoom] base is the reference view.zoomed is measured against, so it cannot be view.zoomed");
    }
    if (p.follows.size() > 1) r.Fail("[[follow]] is given once, for light.carried");
    if (!p.follows.empty() && p.follows.front().component.root != Path::Root::Light) r.Fail("[[follow]] carries light.carried");
    if (const toml::table* t = r.Section("light")) {
        CarriedLight l;
        if (!r.Node(*t, "owner") && !r.Node(*t, "class")) {
            // F.E.A.R. 2: no class name to read it by; the log calls it this.
            l.className = "light";
            l.noRtti = true;
        } else {
            l.owner = r.String(*t, "owner").value_or(std::string{});
            l.className = r.String(*t, "class").value_or(std::string{});
            if (!Identifier(l.owner) || !Identifier(l.className))
                r.Fail("[light] needs the owner's class and the light's class, as their RTTI names them (owner, class), or "
                       "neither where the game code has no RTTI (F.E.A.R. 2)");
        }
        p.light = std::move(l);
    } else if (!p.follows.empty()) {
        r.Fail("[[follow]] turns light.carried, which needs [light]");
    }
    if (const toml::table* t = r.Section("gates")) {
        p.pausedGate = r.Bool(*t, "paused").value_or(p.pausedGate);
        p.playerViewGate = r.Bool(*t, "player_view").value_or(p.playerViewGate);
        p.playerViewCm = r.Number(*t, "player_view_cm").value_or(p.playerViewCm);
        if (!(p.playerViewCm > 0)) r.Fail("[gates] player_view_cm must be above 0");
    }
    if (const toml::table* t = r.Section("collision")) profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("flash")) {
        FlashMovie f;
        f.movieGlobal = r.String(*t, "movie_global").value_or(std::string{});
        if (!ActionScriptPath(f.movieGlobal, "_global."))
            r.Fail("[flash] needs movie_global, an ActionScript global the game reads off its HUD movie each frame (_global.<name>)");
        p.flash = std::move(f);
    }
    if (const toml::table* t = r.Section("reticle")) {
        Reticle ret;
        profile::ReadReticle(r, *t, ret);
        ret.className = r.String(*t, "class").value_or(std::string{});
        ret.clip = r.String(*t, "clip").value_or(std::string{});
        if (!ret.clip.empty()) {
            if (!ret.className.empty()) r.Fail("[reticle] names the crosshair's class or its HUD movie clip, not both");
            if (!ActionScriptPath(ret.clip, "_root.")) r.Fail("[reticle] clip must be the crosshair clip's path, as _root.<path>");
        } else if (!Identifier(ret.className)) {
            r.Fail("[reticle] needs the crosshair's class, as its RTTI names it, or its HUD movie clip");
        }
        p.reticle = std::move(ret);
    }
    if (const toml::table* t = r.Section("head")) {
        Head h;
        h.socket = r.String(*t, "socket").value_or(std::string{});
        h.neck = r.String(*t, "neck").value_or(std::string{});
        h.head = r.String(*t, "head").value_or(std::string{});
        h.neckShare = r.Number(*t, "neck_share").value_or(h.neckShare);
        if (h.socket.empty() || h.neck.empty() || h.head.empty())
            r.Fail("[head] needs the body's eye socket and its neck and head nodes (socket, neck, head)");
        if (!(h.neckShare >= 0 && h.neckShare <= 1)) r.Fail("[head] neck_share must be 0 to 1");
        p.head = std::move(h);
    }
    if (!p.flash) {
        ForEachRead(p, [&](const Path& path) {
            if (path.root == Path::Root::Flash) r.Fail(path.text + " reads the HUD movie, which needs [flash]");
        });
        if (p.reticle && p.reticle->Flash()) r.Fail("[reticle] clip is a clip of the HUD movie, which needs [flash]");
    }
    r.Finish();
    return p;
}

bool HoldsOutsideSinglePlayer(const Profile& p, std::int32_t gameModeNone) {
    using Gate = profile::BasicGate<Path>;
    for (const Gate& g : p.gates)
        if (g.pvp && g.path.root == Path::Root::Engine && g.kind == Gate::Kind::UnlessEquals &&
            g.unreadable == Gate::Unreadable::Block && g.unless.empty() && g.unlessAny.empty() &&
            g.value != static_cast<double>(gameModeNone))
            return true;
    return false;
}

void CheckFits(const Profile& p, lt::Generation generation, const lt::FearLayout& fear) {
    const bool fear2 = generation == lt::Generation::Fear2;
    ForEachRead(p, [&](const Path& path) {
        if (fear2 && (path.root == Path::Root::Console || path.root == Path::Root::Engine))
            throw std::runtime_error(path.text + " is " + (path.root == Path::Root::Console ? "a console variable" : "an engine value") +
                                     ", which this backend does not read in F.E.A.R. 2's engine yet");
        if (!fear2 && !fear.gameMode && path.root == Path::Root::Engine)
            throw std::runtime_error(path.text + " is read through GetGameMode, which this executable's code does not show");
    });
    if (p.light && fear2 && !p.light->noRtti)
        throw std::runtime_error("F.E.A.R. 2's game code has no RTTI, so [light] names no owner or class: the light is laid "
                                 "out by what its game code reads");
    if (p.light && !fear2 && p.light->noRtti)
        throw std::runtime_error("[light] names no owner or class, which only F.E.A.R. 2's light does; F.E.A.R.'s light is "
                                 "found by its RTTI names (owner, class)");
    if (!fear2 && (!fear.multiplayerExe || fear.expansion) && profile::PvpGatesHold(p.anticheat) && !HoldsOutsideSinglePlayer(p, fear.gameModeNone))
        throw std::runtime_error("this executable runs single player and multiplayer alike and the profile has no pvp gate "
                                 "unless_equals on engine.game_mode, other than the no-game mode " +
                                 std::to_string(fear.gameModeNone) +
                                 ", that blocks when unreadable, so a multiplayer match could not be told");
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = "engine defaults (no profile names " + profile::Narrow(exeName) + ")";
    return p;
}

}  // namespace uht::lithtech
