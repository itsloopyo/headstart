// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <stdexcept>

namespace uht::nms::profile {
namespace {

using uht::profile::Reader;

const uht::profile::PathRules<std::string> kRules{
    [](const std::string& text) {
        if (!kValues.count(text) && text != kTorch) {
            std::string known;
            for (const std::string& k : kValues) known += (known.empty() ? "" : ", ") + k;
            throw std::invalid_argument("'" + text + "' is no value the No Man's Sky backend reads (" + known + ", or " + kTorch + " in a [[follow]])");
        }
        return text;
    },
    [](const std::string& text) -> std::string {
        throw std::invalid_argument("class and view_near gates read a game object, and No Man's Sky gates read values: " + text);
    },
};

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "nms", kRules, p);
    for (const Gate& g : p.gates) {
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("class and view_near gates read a game object, and No Man's Sky gates read values");
        if (g.unreadable == Gate::Unreadable::PassIfMissing) r.Fail("pass_if_missing is for paths through named objects, and a value has none");
        if (!g.unless.empty() || !g.unlessAny.empty()) r.Fail("No Man's Sky gates take no unless or unless_any");
        if (!kValues.count(g.path)) r.Fail("'" + g.path + "' is a carried light, and a gate reads a value");
    }
    if (p.follows.size() > 1) r.Fail("the No Man's Sky backend carries one [[follow]], the torch, and the profile names more");
    if (!p.follows.empty() && p.follows.front().component != kTorch) r.Fail("the No Man's Sky backend's [[follow]] is the \"torch\"");
    if (p.ads) r.Fail("the No Man's Sky backend reads no aim state yet, so [ads] would do nothing");
    // The FOV reference is the one drawn at longest; the setting arrives as the
    // global scale on the camera's own field, which the zoom factor already uses.
    if (p.zoom.base) r.Fail("the No Man's Sky backend reads no [zoom] base");
    // Nothing in this backend sweeps a lean against the world yet, and the
    // shared default is on, so a profile has to say it goes without.
    uht::profile::CollisionShared collision;
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, collision);
    if (collision.enabled) r.Fail("the No Man's Sky backend has no lean collision yet: set [collision] enabled = false");
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = "engine defaults (no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) + ")";
    return p;
}

}  // namespace uht::nms::profile
