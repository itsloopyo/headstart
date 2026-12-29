// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gamebryo_profile.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace uht::gamebryo::profile {
namespace {

using Gate = uht::profile::BasicGate<Path>;

bool StartsWith(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

Path ParsePath(const std::string& text) {
    if (text == "menu_mode") return {Path::Kind::MenuMode, {}};
    if (text == "console") return {Path::Kind::Console, {}};
    if (text == "third_person") return {Path::Kind::ThirdPerson, {}};
    if (text == "in_combat") return {Path::Kind::InCombat, {}};
    if (text == "aiming") return {Path::Kind::Aiming, {}};
    if (text == "in_world") return {Path::Kind::InWorld, {}};
    if (StartsWith(text, "menu.") && text.size() > 5) return {Path::Kind::Menu, text.substr(5)};
    if (StartsWith(text, "setting.") && text.size() > 8) return {Path::Kind::Setting, text.substr(8)};
    throw std::invalid_argument("path '" + text +
                                "' is not one the Gamebryo backend reads (menu_mode, console, menu.<Class>, third_person, "
                                "in_combat, aiming, in_world, setting.<Name>)");
}

void RequireTruthValue(uht::profile::Reader& r, const Path& p, const char* where) {
    if (p.kind == Path::Kind::Setting) r.Fail(std::string(where) + " needs a value that is true or false, not a setting");
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    uht::profile::Reader r(text, source);
    const uht::profile::PathRules<Path> rules{ParsePath, ParsePath};
    Profile p;
    uht::profile::ReadShared(r, "gamebryo", rules, p);
    if (const toml::table* t = r.Section("collision")) p.collision = r.Bool(*t, "enabled").value_or(p.collision);
    if (const toml::table* t = r.Section("head")) {
        const auto bone = r.String(*t, "bone");
        if (!bone || bone->empty()) r.Fail("[head] needs bone, the name of the third-person skeleton's head node");
        p.head = Head{*bone};
    }
    if (const toml::table* t = r.Section("frame_rate")) {
        FrameRate f;
        const auto need = [&r, t](const char* key) {
            const auto v = r.String(*t, key);
            if (!v || v->empty()) r.Fail(std::string("[frame_rate] needs ") + key + ", a setting's full name");
            return *v;
        };
        f.timerClamp = need("timer_clamp");
        f.physicsStep = need("physics_step");
        if (t->contains("mods")) f.mods = r.Strings(*t, "mods");
        p.frameRate = std::move(f);
    }

    if (const toml::table* t = r.Section("stereo")) {
        p.stereo.screenM = r.Number(*t, "screen_m").value_or(p.stereo.screenM);
        if (!(p.stereo.screenM > 0) || !std::isfinite(p.stereo.screenM)) r.Fail("[stereo] screen_m must be a distance in metres above 0");
        p.stereo.off = r.String(*t, "off").value_or(std::string{});
        if (t->contains("off") && p.stereo.off.find_first_not_of(" \t") == std::string::npos)
            r.Fail("[stereo] off must say why 3D is not drawn in this game");
    }
    if (const toml::table* t = r.Section("vr")) {
        if (t->contains("stays_in")) p.vr.staysIn = uht::profile::detail::Paths(r, rules, *t, "stays_in");
        for (const Path& path : p.vr.staysIn)
            if (path.kind != Path::Kind::Menu) r.Fail("[vr] stays_in takes menus: menu.<Class>");
    }

    for (const Gate& g : p.gates) {
        if (g.unreadable == Gate::Unreadable::PassIfMissing)
            r.Fail("unreadable = \"pass_if_missing\" has no meaning here: a Gamebryo path does not tell a missing name from a null link; use block or pass");
        if (g.kind != Gate::Kind::WhileTrue && g.kind != Gate::Kind::WhileFalse)
            r.Fail("the Gamebryo backend has only while_true and while_false gates");
        RequireTruthValue(r, g.path, "a gate");
        for (const Path& u : g.unless) RequireTruthValue(r, u, "a gate's unless");
        for (const Path& u : g.unlessAny) RequireTruthValue(r, u, "a gate's unless_any");
    }
    if (p.zoom.base && p.zoom.base->kind != Path::Kind::Setting) r.Fail("[zoom] base must name a setting.<Name>");
    if (p.ads)
        for (const Path& a : p.ads->aiming) RequireTruthValue(r, a, "[ads] aiming");
    // Sections the shared reader takes that this backend does not carry out
    // yet: refused, so a profile never promises what the game will not get.
    if (!p.follows.empty()) r.Fail("the Gamebryo backend does not carry [[follow]] lights yet");
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (auto p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) +
                             "; the Gamebryo backend reads each game's menus and FOV setting from its profile");
}

Request DiscoveryRequest(const Profile& profile) {
    Request request;
    if (profile.zoom.base) request.fovSetting = profile.zoom.base->name;
    request.head = profile.head.has_value();
    const auto add = [&request](const Path& path) {
        if (path.kind == Path::Kind::Menu &&
            std::find(request.menus.begin(), request.menus.end(), path.name) == request.menus.end())
            request.menus.push_back(path.name);
    };
    for (const Gate& g : profile.gates) {
        add(g.path);
        for (const Path& u : g.unless) add(u);
        for (const Path& u : g.unlessAny) add(u);
    }
    if (profile.ads)
        for (const Path& a : profile.ads->aiming) add(a);
    for (const Path& menu : profile.vr.staysIn) add(menu);
    return request;
}

}  // namespace uht::gamebryo::profile
