// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <stdexcept>

namespace uht::nd::profile {
namespace {

using uht::profile::Reader;

// The features a profile may say the game does not have. The sights are read
// by the shared reader ([absent] ads).
constexpr const char* kAbsent[] = {"head", "light-follow", "first-person"};

FirstPerson ReadFirstPerson(Reader& r, const toml::table& t) {
    FirstPerson f;
    if (const toml::node* o = r.Node(t, "eye_offset_m")) {
        const toml::array* a = o->as_array();
        if (!a || a->size() != 3) r.Fail("[first_person] eye_offset_m must be [right, up, ahead] in metres");
        for (std::size_t i = 0; i < 3; ++i) {
            const std::optional<double> v = (*a)[i].value<double>();
            if (!v || !std::isfinite(*v) || std::fabs(*v) > 1.0)
                r.Fail("[first_person] eye_offset_m must be [right, up, ahead] in metres, each within 1");
            f.eyeOffsetM[i] = *v;
        }
    }
    f.faceView = r.Bool(t, "face_view").value_or(false);
    return f;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "naughtydog", "the Naughty Dog engine backend reads nothing by name", p);
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    if (const toml::table* t = r.Section("first_person")) p.firstPerson = ReadFirstPerson(r, *t);
    // Read here rather than with the shared hotkeys: only a game with first person takes the key.
    if (const toml::table* t = r.Section("hotkeys")) {
        if (const auto key = r.String(*t, "first_person")) {
            if (!p.firstPerson) r.Fail("[hotkeys] first_person needs a [first_person] section");
            p.firstPerson->key = *key;
        }
    }
    if (const toml::table* t = r.Section("absent")) {
        for (const auto& [k, node] : *t) {
            const std::string name(k.str());
            if (name == "ads") continue;
            if (std::find_if(std::begin(kAbsent), std::end(kAbsent), [&](const char* f) { return name == f; }) == std::end(kAbsent))
                r.Fail("[absent] " + name + " is not a feature [absent] can name here");
            const std::string why = r.String(*t, name.c_str()).value_or(std::string{});
            if (why.find_first_not_of(" \t") == std::string::npos) r.Fail("[absent] " + name + " must say what the game does not have");
            if (name == "first-person" && p.firstPerson) r.Fail("[absent] first-person beside a [first_person] section");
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

}  // namespace uht::nd::profile
