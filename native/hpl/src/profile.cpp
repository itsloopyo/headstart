// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <stdexcept>

namespace uht::hpl::profile {
namespace {

using uht::profile::PathRules;
using uht::profile::Reader;

// The features a profile may say the game does not have. The sights are read
// by the shared reader ([absent] ads).
constexpr const char* kAbsent[] = {"head", "light-follow", "crosshair"};

const PathRules<Path> kRules{
    [](const std::string& text) { return ParsePath(text); },
    [](const std::string& text) -> Path {
        throw std::invalid_argument("path '" + text + "' names a root alone; the HPL backend has no class gate");
    },
};

}  // namespace

Path ParsePath(const std::string& text) {
    // A gate's path names a script function; a [[follow]]'s, a held model.
    if (text.empty() || std::isdigit(static_cast<unsigned char>(text[0])))
        throw std::invalid_argument("path '" + text + "' is not the name of a script function or a held model");
    for (const char c : text)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_')
            throw std::invalid_argument("path '" + text + "' is not the name of a script function or a held model (letters, digits and _ only)");
    return {text, text};
}

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "hpl", kRules, p);
    using Kind = uht::profile::BasicGate<Path>::Kind;
    for (const auto& g : p.gates) {
        if (g.kind == Kind::Class || g.kind == Kind::ViewNear)
            r.Fail("the HPL backend has no " + std::string(g.kind == Kind::Class ? "class" : "view_near") + " gate (" + g.reason + ")");
        // A gate here calls a script function, which always answers.
        if (!g.unless.empty() || !g.unlessAny.empty()) r.Fail("the HPL backend reads no unless or unless_any on a gate (" + g.reason + ")");
        if (g.unreadable != uht::profile::BasicGate<Path>::Unreadable::Block)
            r.Fail("the HPL backend's gates call a function that always answers, so unreadable has no meaning (" + g.reason + ")");
    }
    if (p.ads) r.Fail("[ads] is not read by the HPL backend: the HPL games it reads have no sights");
    if (p.zoom.base) r.Fail("[zoom] base is not read by the HPL backend: zoom is judged against the FOV the camera draws at");
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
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
    if (const toml::table* t = r.Section("held")) {
        for (const std::string& name : r.Strings(*t, "carried")) {
            uht::profile::detail::ParseWith<Path>(r, ParsePath, name);
            if (std::find(p.carried.begin(), p.carried.end(), name) != p.carried.end()) r.Fail("[held] carried names " + name + " twice");
            if (std::any_of(p.follows.begin(), p.follows.end(), [&](const auto& f) { return f.component.text == name; }))
                r.Fail("[held] carried and a [[follow]] both name " + name + ": a held model is turned with the head or not, not both");
            p.carried.push_back(name);
        }
        if (p.carried.empty()) r.Fail("[held] carried names no held model");
    }
    if (!p.follows.empty() && p.absent.count("light-follow"))
        r.Fail("[absent] light-follow and a [[follow]] together: a profile either names the held models that turn or says the game has none");
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = uht::profile::EngineDefaultsSource(dir, exeName);
    return p;
}

}  // namespace uht::hpl::profile
