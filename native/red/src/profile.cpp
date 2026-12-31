// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <stdexcept>

namespace uht::red::profile {
namespace {

void CheckNames(uht::profile::Reader& r, const std::vector<std::string>& names, const char* key) {
    for (const std::string& n : names)
        if (n.empty()) r.Fail(std::string("[collision] ") + key + " has an empty group name");
}

void ReadLeanGroups(uht::profile::Reader& r, const uht::profile::PathRules<path::Path>& rules, const toml::table& t,
                    LeanGroups& out) {
    if (r.Node(t, "groups")) {
        out.groups = r.Strings(t, "groups");
        if (out.groups.empty()) r.Fail("[collision] groups needs at least one collision group");
        CheckNames(r, out.groups, "groups");
    }
    out.seatedWhen = uht::profile::detail::Paths(r, rules, t, "seated_when", true);
    out.seatedUnless = uht::profile::detail::Paths(r, rules, t, "seated_unless", true);
    if (r.Node(t, "seated_groups")) {
        out.seatedGroups = r.Strings(t, "seated_groups");
        if (out.seatedGroups.empty()) r.Fail("[collision] seated_groups needs at least one collision group");
        CheckNames(r, out.seatedGroups, "seated_groups");
    }
    if (out.seatedWhen.empty() != out.seatedGroups.empty())
        r.Fail("[collision] seated_when and seated_groups go together: one names when the player is seated, the other what the lean "
               "is cast against then");
    if (!out.seatedUnless.empty() && out.seatedWhen.empty()) r.Fail("[collision] seated_unless needs seated_when");
}

}  // namespace

const std::vector<std::string>& LeanGroupsFor(const LeanGroups& lean, bool seated) {
    return seated && !lean.seatedGroups.empty() ? lean.seatedGroups : lean.groups;
}

Profile Parse(const std::string& text, const std::string& source) {
    uht::profile::Reader r(text, source);
    Profile p;
    const uht::profile::PathRules<path::Path> rules{path::Parse, [](const std::string& s) -> path::Path {
                                                        throw std::invalid_argument("'" + s + "' is a root alone, and the REDengine backend has no class gate");
                                                    }};
    uht::profile::ReadShared(r, "red", rules, p);
    if (const toml::table* t = r.Section("collision")) {
        uht::profile::ReadCollision(r, *t, p.collision);
        ReadLeanGroups(r, rules, *t, p.lean);
    }
    if (const toml::table* t = r.Section("vr")) {
        p.eyeRaiseM = r.Number(*t, "eye_raise_m").value_or(0);
        if (!(p.eyeRaiseM > 0 && p.eyeRaiseM <= 0.5)) r.Fail("[vr] eye_raise_m must be over 0 and at most 0.5");
        p.eyeRaiseUnless = uht::profile::detail::Paths(r, rules, *t, "eye_raise_unless", true);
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

}  // namespace uht::red::profile
