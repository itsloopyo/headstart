// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <set>
#include <stdexcept>

#include "values.h"

namespace uht::four_a::profile {
namespace {

using uht::profile::Reader;

const uht::profile::PathRules<std::string> kRules{
    [](const std::string& text) {
        if (text.empty()) throw std::invalid_argument("a path names a value, and this one is empty");
        return text;
    },
    [](const std::string& text) -> std::string {
        throw std::invalid_argument("class and view_near gates read a game object, and 4A gates read values: " + text);
    },
};

}  // namespace

std::vector<std::string> ValuesRead(const Profile& p) {
    std::set<std::string> read;
    for (const Gate& g : p.gates) read.insert(g.path);
    for (const auto& f : p.follows) read.insert(f.component);
    if (p.ads)
        for (const std::string& a : p.ads->aiming) read.insert(a);
    return {read.begin(), read.end()};
}

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadShared(r, "4a", kRules, p, uht::profile::DrawsGameFov::Yes);

    for (const Gate& g : p.gates) {
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("class and view_near gates read a game object, and 4A gates read values");
        if (g.unreadable == Gate::Unreadable::PassIfMissing)
            r.Fail("pass_if_missing is for paths through named objects, and a 4A value has none");
        if (!g.unless.empty() || !g.unlessAny.empty()) r.Fail("4A gates take no unless or unless_any yet");
    }
    for (const std::string& name : ValuesRead(p))
        if (!values::kDiscovered.count(name)) {
            std::string known;
            for (const auto& [k, w] : values::kDiscovered) known += (known.empty() ? "" : ", ") + k;
            r.Fail("'" + name + "' is no value discovery finds (" + known + ")");
        }
    for (const auto& f : p.follows)
        if (values::kDiscovered.at(f.component) != values::Width::U64)
            r.Fail("[[follow]] " + f.component + " is a state, and a follow needs a carried object's address (equipment or torch)");
    if (p.ads)
        for (const std::string& a : p.ads->aiming)
            if (values::kDiscovered.at(a) == values::Width::U64)
                r.Fail("[ads] aiming " + a + " is an object's address, and an aiming path needs a state");
    // The FOV comes off the camera block's own projection; the reference is
    // the FOV drawn at longest, since nothing reads the game's setting yet.
    if (p.zoom.base) r.Fail("the 4A backend reads no [zoom] base yet; the reference is the FOV drawn at longest");
    // Nothing in this backend sweeps a lean against the world yet, and the
    // shared default is on, so a profile has to say it goes without.
    uht::profile::CollisionShared collision;
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, collision);
    if (collision.enabled) r.Fail("the 4A backend has no lean collision yet: set [collision] enabled = false");
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = "engine defaults (no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) + ")";
    return p;
}

}  // namespace uht::four_a::profile
