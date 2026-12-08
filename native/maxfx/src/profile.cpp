// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

#include "decode.h"

namespace uht::maxfx::profile {
namespace {

using uht::profile::Reader;
using Gate = uht::profile::BasicGate<Path>;

// The features a profile may say the game does not have. The sights are read
// by the shared reader ([absent] ads).
constexpr const char* kAbsent[] = {"head", "light-follow"};

Path Root(const std::string& text) {
    Path p;
    p.text = text;
    if (text == "camera") p.kind = Path::Kind::Camera;
    else if (text == "focus") p.kind = Path::Kind::Focus;
    else throw std::invalid_argument("'" + text + "' is not camera or focus, the classes a class gate reads");
    return p;
}

}  // namespace

Path ParsePath(const std::string& text) {
    Path p;
    p.text = text;
    if (text == "camera.zoomed") {
        p.kind = Path::Kind::CameraZoomed;
        return p;
    }
    if (text.rfind("export:", 0) != 0)
        throw std::invalid_argument("'" + text + "' is not camera.zoomed or export:<dll>!<decorated name>");
    const std::size_t bang = text.find('!');
    if (bang == std::string::npos || bang == 7 || bang + 1 == text.size())
        throw std::invalid_argument("'" + text + "' needs a DLL and a decorated name, export:<dll>!<decorated name>");
    const std::string module = text.substr(7, bang - 7);
    p.symbol = text.substr(bang + 1);
    if (const std::string why = decode::StaticBoolProblem(p.symbol); !why.empty()) throw std::invalid_argument(why);
    p.kind = Path::Kind::Export;
    p.module = std::wstring(module.begin(), module.end());
    return p;
}

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "maxfx", uht::profile::PathRules<Path>{&ParsePath, &Root}, p);
    if (p.exes.empty()) r.Fail("[game] needs exe, the game this profile is for");
    for (const Gate& g : p.gates) {
        if (g.unreadable == Gate::Unreadable::PassIfMissing)
            r.Fail("unreadable = \"pass_if_missing\" has no meaning here: a MAX-FX path does not tell a missing name from a null link; use block or pass");
        const bool classes = g.path.kind == Path::Kind::Camera || g.path.kind == Path::Kind::Focus;
        if (g.kind == Gate::Kind::Class && !classes) r.Fail("a class gate reads camera or focus, not " + g.path.text);
        if (g.kind == Gate::Kind::ViewNear) r.Fail("the MAX-FX backend takes no view_near gate");
    }
    if (!p.follows.empty()) r.Fail("the MAX-FX backend has no [[follow]]");
    if (p.zoom.base) r.Fail("the MAX-FX backend reads no [zoom] base; the reference is the field of view drawn at longest");
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("level_camera")) {
        const std::optional<std::string> held = r.String(*t, "held_by");
        if (!held || held->find_first_not_of(" \t") == std::string::npos) r.Fail("[level_camera] needs held_by, the class the level camera is kept in");
        p.levelCameraHeldBy = *held;
    }
    if (const toml::table* t = r.Section("widescreen")) {
        const std::optional<bool> on = r.Bool(*t, "enabled");
        if (!on) r.Fail("[widescreen] needs enabled");
        p.widescreen = *on;
    }
    if (const toml::table* t = r.Section("absent")) {
        for (const auto& [k, node] : *t) {
            const std::string name(k.str());
            if (name == "ads") continue;
            if (std::find_if(std::begin(kAbsent), std::end(kAbsent), [&](const char* f) { return name == f; }) == std::end(kAbsent))
                r.Fail("[absent] " + name + " is not a feature [absent] can name here");
            const std::string why = r.String(*t, name.c_str()).value_or(std::string{});
            if (why.find_first_not_of(" \t") == std::string::npos) r.Fail("[absent] " + name + " must say what the game does not have");
            p.absent[name] = why;
        }
    }
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = uht::profile::EngineDefaultsSource(dir, exeName);
    return p;
}

}  // namespace uht::maxfx::profile
