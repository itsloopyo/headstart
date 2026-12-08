// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <stdexcept>

namespace uht::bedrock::profile {
namespace {

using uht::profile::Reader;

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "bedrock", "the Bedrock backend reads nothing by name", p);
    if (const toml::table* gates = r.Section("gates")) {
        p.gates.menu = r.Bool(*gates, "menu").value_or(p.gates.menu);
    }
    if (r.Section("position"))
        r.Fail("the Bedrock backend lays the lean in the game's own view space (pose_composition.h), so [position] would change nothing");
    if (const toml::table* collision = r.Section("collision")) uht::profile::ReadCollision(r, *collision, p.collision);
    if (const toml::table* reticle = r.Section("reticle")) {
        uht::profile::ReadReticle(r, *reticle, p.reticle);
        p.reticle.enabled = r.Bool(*reticle, "enabled").value_or(p.reticle.enabled);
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

}  // namespace uht::bedrock::profile
