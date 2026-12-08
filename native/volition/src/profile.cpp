// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace uht::volition::profile {
namespace {

using uht::profile::Reader;

// The features a profile may say the game does not have. The sights are read
// by the shared reader ([absent] ads).
constexpr const char* kAbsent[] = {"head", "light-follow"};

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "volition", "the Volition backend reads nothing by name", p);
    if (r.Section("collision")) r.Fail("[collision] tunes lean collision, and the Volition backend does not trace the world");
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
    throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) +
                             "; the Volition backend runs only a game a profile names");
}

}  // namespace uht::volition::profile
