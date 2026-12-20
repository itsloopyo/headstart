// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <stdexcept>

namespace uht::anvil::profile {

Profile Parse(const std::string& text, const std::string& source) {
    uht::profile::Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "anvil", "the AnvilNext backend reads nothing by name", p, uht::profile::DrawsGameFov::No);
    if (const toml::table* t = r.Section("collision")) uht::profile::ReadCollision(r, *t, p.collision);
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName));
}

}  // namespace uht::anvil::profile
