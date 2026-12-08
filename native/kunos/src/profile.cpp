// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <set>
#include <stdexcept>

namespace uht::kunos::profile {
namespace {

using uht::profile::Reader;

const uht::profile::PathRules<std::string> kRules{
    [](const std::string& text) -> std::string {
        throw std::invalid_argument("the Kunos backend reads no game values, so nothing can name " + text);
    },
    [](const std::string& text) -> std::string {
        throw std::invalid_argument("the Kunos backend reads no game objects, so nothing can name " + text);
    },
};

bool PlainName(const std::string& s) {
    if (s.empty() || (s[0] >= '0' && s[0] <= '9')) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "kunos", kRules, p);
    if (p.exes.empty()) r.Fail("[game] needs exe, the game this profile is for");
    // The session gate is the telemetry page and nothing in a car is carried,
    // aimed or zoomed, so these have nowhere to go; a profile naming them
    // would be ignored without a word.
    if (!p.gates.empty()) r.Fail("the Kunos backend takes no [[gate]]: the telemetry page gates the session");
    if (!p.follows.empty()) r.Fail("the Kunos backend has no [[follow]]");
    if (p.ads) r.Fail("the Kunos backend has no [ads]");
    if (p.zoom.enabled) r.Fail("the Kunos backend reads no FOV: set [zoom] enabled = false");

    const toml::table* view = r.Section("view");
    if (!view) r.Fail("has no [view]; a Kunos profile names its camera classes there");
    p.cameras = r.Strings(*view, "cameras");
    if (p.cameras.empty()) r.Fail("[view] cameras names no camera class, so nothing would track");
    std::set<std::string> seen;
    for (const std::string& c : p.cameras) {
        if (!PlainName(c)) r.Fail("[view] cameras: '" + c + "' is not a plain C++ class name");
        if (!seen.insert(c).second) r.Fail("[view] cameras names " + c + " twice");
    }
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    const auto p = uht::profile::Find<Profile>(dir, exeName, &Parse);
    if (!p)
        throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) +
                                 "; the backend needs one to know the game's cameras");
    return *p;
}

}  // namespace uht::kunos::profile
