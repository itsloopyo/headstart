// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace uht::frostbite::profile {
namespace {

using uht::profile::Reader;

// The features a profile may say the game does not have. The sights are read
// by the shared reader ([absent] ads).
constexpr const char* kAbsent[] = {"head", "light-follow", "first-person"};

FirstPerson ReadFirstPerson(Reader& r, const toml::table& t) {
    FirstPerson f;
    f.eyeOffsetM = uht::profile::ReadEyeOffsetM(r, t);
    return f;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "frostbite", "the Frostbite backend reads nothing by name", p);
    if (r.Section("collision")) r.Fail("[collision] tunes the lean's wall check, and the Frostbite backend has none");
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
            p.absent[name] = why;
        }
        if (p.firstPerson && p.absent.count("first-person"))
            r.Fail("[absent] first-person says the game has no first person, and [first_person] adds one: give one or the other");
    }
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    std::wstring stem = exeName;
    if (const std::size_t dot = stem.find_last_of(L'.'); dot != std::wstring::npos) stem.resize(dot);
    p.source = "engine defaults (no " + uht::profile::Narrow(dir + L"\\" + stem + L".toml") + ", and no profile names " +
               uht::profile::Narrow(exeName) + ")";
    return p;
}

}  // namespace uht::frostbite::profile
