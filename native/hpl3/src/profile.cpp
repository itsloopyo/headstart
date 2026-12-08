// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

#include "text.h"

namespace uht::hpl3 {
namespace {

bool Identifier(const std::string& s) {
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0]))) return false;
    for (const char c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
    return true;
}

const profile::PathRules<Path> kRules{
    [](const std::string& text) { return ParsePath(text); },
    [](const std::string& text) -> Path {
        throw std::invalid_argument("path '" + text + "' names a root alone; HPL3 has no class gate");
    },
};

// The features [absent] can say a game lacks, by their feature line names.
constexpr const char* kAbsent[] = {"head", "crosshair", "light-follow", "ads"};

}  // namespace

Path ParsePath(const std::string& full) {
    std::string text = full;
    std::optional<double> equals;
    if (const std::size_t eq = full.find("=="); eq != std::string::npos) {
        const std::string number = Trim(full.substr(eq + 2));
        std::size_t used = 0;
        double v = 0;
        try {
            v = std::stod(number, &used);
        } catch (const std::exception&) {
            used = 0;
        }
        if (number.empty() || used != number.size())
            throw std::invalid_argument("path '" + full + "' compares with '" + number + "', which is not a number");
        equals = v;
        text = Trim(full.substr(0, eq));
    }
    const std::size_t dot = text.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == text.size())
        throw std::invalid_argument("path '" + full + "' is not <root>.<name>");
    const std::string root = text.substr(0, dot);
    Path p;
    p.text = full;
    p.equals = equals;
    p.name = text.substr(dot + 1);
    if (root == "light") {
        p.root = Path::Root::Light;
        if (equals) throw std::invalid_argument("path '" + full + "' compares a light, which is not a value");
        if (p.name.find_first_of(" .") != std::string::npos)
            throw std::invalid_argument("path '" + full + "' names a light with a space or a dot in it");
        return p;
    }
    if (root == "config") {
        const std::size_t second = p.name.find('.');
        p.root = Path::Root::Config;
        p.owner = "cConfigFile";
        if (second != std::string::npos) {
            p.level = p.name.substr(0, second);
            p.key = p.name.substr(second + 1);
        }
        if (!Identifier(p.level) || !Identifier(p.key))
            throw std::invalid_argument("path '" + full + "' is not config.<Level>.<Key>");
        p.name = "GetFloat";
        return p;
    }
    if (!Identifier(p.name)) throw std::invalid_argument("path '" + full + "' names no script function after the dot");
    if (root == "player") p.root = Path::Root::Player, p.owner = "cLuxPlayer";
    else if (root == "camera") p.root = Path::Root::Camera, p.owner = "cCamera";
    else if (root == "viewport") p.root = Path::Root::Viewport, p.owner = "cViewport";
    else if (root == "map") p.root = Path::Root::Map, p.owner = "cLuxMap";
    else if (Identifier(root)) p.root = Path::Root::Global, p.owner = root;
    else throw std::invalid_argument("path '" + full + "' starts from '" + root + "', which is not a root");
    return p;
}

bool NameMatches(std::string_view pattern, std::string_view name) {
    // Iterative wildcard match: remember the last star and retry from there.
    std::size_t p = 0, n = 0, star = std::string_view::npos, mark = 0;
    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            mark = n;
        } else if (p < pattern.size() && std::tolower(static_cast<unsigned char>(pattern[p])) ==
                                             std::tolower(static_cast<unsigned char>(name[n]))) {
            ++p, ++n;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            n = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

Profile Parse(const std::string& text, const std::string& source) {
    profile::Reader r(text, source);
    Profile p;
    profile::ReadShared(r, "hpl3", kRules, p, profile::DrawsGameFov::Yes);
    for (const auto& g : p.gates) {
        if (g.unreadable == profile::BasicGate<Path>::Unreadable::PassIfMissing)
            r.Fail("unreadable = \"pass_if_missing\" has no meaning here: an HPL3 path is unreadable only through a null link, never a missing name; use block or pass");
        using Kind = profile::BasicGate<Path>::Kind;
        if (g.kind == Kind::Class || g.kind == Kind::ViewNear)
            r.Fail("HPL3 has no " + std::string(g.kind == Kind::Class ? "class" : "view_near") + " gate (" + g.reason + ")");
        if (g.path.root == Path::Root::Light) r.Fail("a gate reads a script function, not a light (" + g.path.text + ")");
    }
    for (const auto& f : p.follows)
        if (f.component.root != Path::Root::Light)
            r.Fail("[[follow]] carries a light (light.<name>), not " + f.component.text);
    if (p.ads)
        for (const Path& a : p.ads->aiming)
            if (a.root == Path::Root::Light) r.Fail("[ads] aiming reads a script function, not a light");
    if (p.zoom.base && p.zoom.base->root == Path::Root::Light) r.Fail("[zoom] base reads a script function, not a light");
    if (p.zoom.base && p.zoom.base->equals) r.Fail("[zoom] base reads an angle, not a comparison");
    if (const toml::table* t = r.Section("zoom")) {
        if (const auto unit = r.String(*t, "base_unit")) {
            if (*unit != "radians" && *unit != "degrees") r.Fail("[zoom] base_unit must be radians or degrees, not " + *unit);
            if (!p.zoom.base) r.Fail("[zoom] base_unit says what the base reads, and there is no base");
            p.zoomBaseDegrees = *unit == "degrees";
        }
    }
    if (const toml::table* t = r.Section("head")) {
        Head h;
        h.body = r.String(*t, "body").value_or(std::string{});
        h.neck = r.String(*t, "neck").value_or(std::string{});
        h.bone = r.String(*t, "bone").value_or(std::string{});
        h.neckShare = r.Number(*t, "neck_share").value_or(h.neckShare);
        if (h.body.empty() || h.neck.empty() || h.bone.empty())
            r.Fail("[head] needs the body entity and its neck and head bones (body, neck, bone)");
        if (std::count(h.body.begin(), h.body.end(), '*') > 1)
            r.Fail("[head] body has one * for the number the game appends, not " + h.body);
        if (!(h.neckShare >= 0 && h.neckShare <= 1)) r.Fail("[head] neck_share must be 0 to 1");
        p.head = std::move(h);
    }
    if (const toml::table* t = r.Section("gates")) {
        p.playerActiveGate = r.Bool(*t, "player_active").value_or(true);
        p.pausedGate = r.Bool(*t, "paused").value_or(true);
        p.playerCameraGate = r.Bool(*t, "player_camera").value_or(true);
    }
    if (const toml::table* t = r.Section("collision")) profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("reticle")) {
        Reticle ret;
        profile::ReadReticle(r, *t, ret);
        ret.sprites = r.Strings(*t, "sprites", true);
        ret.centredGui = r.Bool(*t, "centred_gui").value_or(false);
        if (ret.sprites.empty() && !ret.centredGui)
            r.Fail("[reticle] needs the crosshair's sprites, or centred_gui = true");
        p.reticle = std::move(ret);
    }
    if (const toml::table* t = r.Section("absent")) {
        for (const auto& [k, node] : *t) {
            const std::string name(k.str());
            bool known = false;
            for (const char* f : kAbsent) known = known || name == f;
            if (!known) r.Fail("[absent] " + name + " is not a feature [absent] can name");
            const std::string why = r.String(*t, name.c_str()).value_or(std::string{});
            if (why.empty()) r.Fail("[absent] " + name + " must say what the game does not have");
            const bool has = (name == "crosshair" && p.reticle) || (name == "ads" && p.ads) ||
                             (name == "light-follow" && !p.follows.empty()) || (name == "head" && p.head);
            if (has) r.Fail("[absent] " + name + " says the game has none, and the profile sets it up");
            p.absent[name] = why;
        }
    }
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = "engine defaults (no profile names " + profile::Narrow(exeName) + ")";
    return p;
}

}  // namespace uht::hpl3
