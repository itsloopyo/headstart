// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <stdexcept>

namespace uht::source {
namespace {

Path Rooted(const std::string& text, bool alone) {
    Path p;
    p.text = text;
    std::size_t at = 0;
    while (true) {
        const std::size_t dot = text.find('.', at);
        const std::string part = text.substr(at, dot == std::string::npos ? std::string::npos : dot - at);
        if (part.empty()) throw std::invalid_argument("path '" + text + "' has an empty name in it");
        if (p.root.empty()) p.root = part;
        else p.props.push_back(part);
        if (dot == std::string::npos) break;
        at = dot + 1;
    }
    bool known = false;
    for (const char* r : kRoots) known = known || p.root == r;
    if (!known)
        throw std::invalid_argument("path '" + text + "' starts from '" + p.root + "', which is not local, weapon, engine or rules");
    if (!alone && p.props.empty()) throw std::invalid_argument("path '" + text + "' names no property");
    const auto oneOf = [&](const auto& props, const char* says) {
        bool prop = false;
        for (const char* e : props) prop = prop || (p.props.size() == 1 && p.props[0] == e);
        if (!prop) throw std::invalid_argument("path '" + text + "' is not " + says);
    };
    if (p.root == "engine") oneOf(kEngineProps, "engine.max_clients");
    if (p.root == "rules") oneOf(kRulesProps, "rules.player_controlled_zombies");
    return p;
}

// Whether a `gate` whose path reads `x` holds the pose off.
bool Blocks(const Gate& gate, double x) {
    switch (gate.kind) {
        case Gate::Kind::WhileTrue: return x != 0;
        case Gate::Kind::WhileFalse: return x == 0;
        case Gate::Kind::WhileEquals: return x == gate.value;
        case Gate::Kind::UnlessEquals: return x != gate.value;
        case Gate::Kind::WhileAbove: return x > gate.value;
        case Gate::Kind::WhileBelow: return x < gate.value;
        case Gate::Kind::Class:
        case Gate::Kind::ViewNear: break;
    }
    throw std::logic_error("a class or view_near gate got past Parse");
}

const profile::PathRules<Path> kRules{
    [](const std::string& text) { return Rooted(text, false); },
    [](const std::string& text) { return Rooted(text, true); },
};

}  // namespace

Path ParsePath(const std::string& text) { return Rooted(text, false); }

bool OnEntity(const Path& path) { return path.root == "local" || path.root == "weapon"; }

std::string ModOfClient(const std::wstring& clientPath) {
    std::vector<std::wstring> parts;
    for (std::size_t at = 0;;) {
        const std::size_t sep = clientPath.find_first_of(L"\\/", at);
        parts.push_back(clientPath.substr(at, sep == std::wstring::npos ? std::wstring::npos : sep - at));
        if (sep == std::wstring::npos) break;
        at = sep + 1;
    }
    std::size_t bin = parts.size() >= 2 ? parts.size() - 2 : 0;
    const bool clDlls = bin >= 1 && _wcsicmp(parts[bin].c_str(), L"cl_dlls") == 0;
    if (!clDlls && bin >= 2 && _wcsicmp(parts[bin].c_str(), L"win64") == 0) --bin;
    // A drive (C:) is not a mod folder.
    if (bin < 1 || (!clDlls && _wcsicmp(parts[bin].c_str(), L"bin") != 0) || parts[bin - 1].empty() || parts[bin - 1].back() == L':')
        throw std::runtime_error("client.dll is at " + profile::Narrow(clientPath) +
                                 ", not in a <mod>\\bin, <mod>\\bin\\win64 or <mod>\\cl_dlls folder");
    return profile::Narrow(parts[bin - 1]);
}

Profile Parse(const std::string& text, const std::string& source) {
    profile::Reader r(text, source);
    Profile p;
    profile::ReadShared(r, "source", kRules, p, profile::DrawsGameFov::Yes);
    if (!p.follows.empty())
        r.Fail("[[follow]] has nothing to follow in Source: the flashlight follows the head by itself, at the player's "
               "LightMultiplier");
    for (const Gate& gate : p.gates)
        if (gate.kind == Gate::Kind::Class || gate.kind == Gate::Kind::ViewNear)
            r.Fail("the Source backend reads no class or view_near gate (" + gate.path.text + ")");
    if (const toml::table* t = r.Section("game")) {
        if (const auto mod = r.String(*t, "mod")) p.mods.push_back(*mod);
        for (std::string& also : r.Strings(*t, "also_mod")) p.mods.push_back(std::move(also));
    }
    if (const toml::table* t = r.Section("gates")) {
        p.gameUiGate = r.Bool(*t, "game_ui").value_or(p.gameUiGate);
        p.cursorGate = r.Bool(*t, "cursor").value_or(p.cursorGate);
    }
    if (const toml::table* t = r.Section("collision")) {
        profile::ReadCollision(r, *t, p.collision);
        p.leanHitsEntities = r.Bool(*t, "entities").value_or(false);
    }
    if (const toml::table* t = r.Section("reticle")) {
        profile::ReadReticle(r, *t, p.reticle);
        p.marker = r.Bool(*t, "marker").value_or(false);
    }
    if (const toml::table* t = r.Section("flashlight")) {
        p.lightMultiplier = r.Number(*t, "multiplier");
        if (p.lightMultiplier && (!(*p.lightMultiplier >= 0) || *p.lightMultiplier > 5))
            r.Fail("[flashlight] multiplier must be 0 to 5, as LightMultiplier is");
    }
    const auto off = [&](const toml::table& t, const char* what) {
        std::string why = r.String(t, "off").value_or(std::string{});
        if (t.contains("off") && why.find_first_not_of(" \t") == std::string::npos) r.Fail(what);
        return why;
    };
    if (const toml::table* t = r.Section("stereo")) {
        p.stereo.screenM = r.Number(*t, "screen_m").value_or(p.stereo.screenM);
        if (!(p.stereo.screenM > 0) || !std::isfinite(p.stereo.screenM)) r.Fail("[stereo] screen_m must be a distance in metres above 0");
        p.stereo.off = off(*t, "[stereo] off must say why 3D is not drawn in this game");
    }
    if (const toml::table* t = r.Section("vr")) {
        p.vr.scale = r.Number(*t, "scale").value_or(p.vr.scale);
        if (!(p.vr.scale > 0) || !std::isfinite(p.vr.scale)) r.Fail("[vr] scale must be a number above 0");
        profile::ReadGlass(r, kRules, *t, p.vr);
        if (const auto scope = r.String(*t, "own_scope")) {
            p.vr.ownScope = profile::detail::ParseWith(r, kRules.path, *scope);
            if (!OnEntity(*p.vr.ownScope)) r.Fail("[vr] own_scope must start from weapon or local");
            if (p.vr.glass.empty()) r.Fail("[vr] own_scope goes with glass");
        }
        p.vr.off = off(*t, "[vr] off must say why nobody can stand inside this game");
    }
    r.Finish();
    return p;
}

bool AnyTruthy(const std::vector<Path>& paths, const ReadPath& read) {
    for (const Path& p : paths)
        if (const Reading r = read(p); r.value && *r.value != 0) return true;
    return false;
}

bool AllTruthy(const std::vector<Path>& paths, const ReadPath& read) {
    return !paths.empty() && std::ranges::all_of(paths, [&](const Path& p) {
        const Reading r = read(p);
        return r.value && *r.value != 0;
    });
}

bool LooksThrough(const Profile::Vr& vr, const ReadPath& read) {
    return AllTruthy(vr.glass, read) || (vr.ownScope && AnyTruthy({*vr.ownScope}, read));
}

std::vector<std::string> DropUnknownGlass(Profile::Vr& vr, const std::function<bool(const std::string& name)>& known) {
    const auto unknown = [&](const Path& p) { return OnEntity(p) && !std::ranges::all_of(p.props, known); };
    std::vector<std::string> gone;
    for (const Path& p : vr.glass)
        if (unknown(p)) gone.push_back(p.text);
    // Without one of them the others would bring the glass up for more than a scope.
    if (!gone.empty()) vr.glass.clear();
    if (vr.ownScope && unknown(*vr.ownScope)) {
        gone.push_back(vr.ownScope->text);
        vr.ownScope.reset();
    }
    return gone;
}

std::string HeldBy(const Profile& profile, bool inGame, const ReadPath& read) {
    if (!inGame) return "not in a game";
    for (const Gate& gate : profile.gates) {
        if (!gate.unless.empty()) {
            bool all = true;
            for (const Path& p : gate.unless) {
                const Reading r = read(p);
                all = all && r.value && *r.value != 0;
            }
            if (all) continue;
        }
        if (AnyTruthy(gate.unlessAny, read)) continue;
        const Reading r = read(gate.path);
        if (!r.value) {
            const bool pass = gate.unreadable == Gate::Unreadable::Pass || (gate.unreadable == Gate::Unreadable::PassIfMissing && r.missing);
            if (pass) continue;
            return gate.reason + " (" + gate.path.text + " unreadable: " + r.why + ")";
        }
        const double x = *r.value;
        if (Blocks(gate, x) && !::uht::profile::CutsceneLifted(gate)) {
            char value[32];
            std::snprintf(value, sizeof(value), "%g", x);
            return gate.reason + " (" + gate.path.text + " " + value + ")";
        }
    }
    return {};
}

Profile Load(const std::wstring& dir, const std::string& mod, const std::function<profile::ExeFacts()>& exe) {
    const std::wstring named = dir + L"\\" + std::wstring(mod.begin(), mod.end()) + L".toml";
    const std::vector<std::wstring> files = profile::detail::ProfileFiles(dir);
    for (const std::wstring& file : files)
        if (_wcsicmp(file.c_str(), named.c_str()) == 0) {
            Profile p = Parse(profile::detail::ReadFile(file), profile::Narrow(file));
            profile::RefuseAntiCheat(p.anticheat, p.source);
            return p;
        }
    std::optional<profile::ExeFacts> facts;
    std::vector<Profile> found;
    for (const std::wstring& file : files) {
        Profile p = Parse(profile::detail::ReadFile(file), profile::Narrow(file));
        bool forMod = false;
        for (const std::string& m : p.mods) forMod = forMod || _stricmp(m.c_str(), mod.c_str()) == 0;
        if (forMod && profile::ProductAndFilesHold(p.product, p.files, facts, exe)) found.push_back(std::move(p));
    }
    if (found.size() > 1)
        throw std::runtime_error("profiles " + found[0].source + " and " + found[1].source + " both name the mod " + mod +
                                 "; tell them apart with [game] files or product");
    if (found.size() == 1) {
        profile::RefuseAntiCheat(found.front().anticheat, found.front().source);
        return std::move(found.front());
    }
    Profile p;
    p.source = "engine defaults (no " + profile::Narrow(named) + ", and no profile names the mod " + mod + ")";
    // Nothing says whether another player can be fought on this mod's
    // servers, so online it holds the pose off.
    Gate online;
    online.kind = Gate::Kind::WhileAbove;
    online.path = ParsePath("engine.max_clients");
    online.value = 1;
    online.reason = "on a multiplayer server, and no profile says this mod's online play is co-op";
    online.pvp = true;
    p.gates.push_back(std::move(online));
    return p;
}

}  // namespace uht::source
