// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <stdexcept>

namespace uht::lionhead::profile {
namespace {

using uht::profile::Reader;

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "lionhead", "the Lionhead backend reads nothing by name", p);
    // Only [collision] enabled: the eye is held off the land by the game camera's
    // own radius (lean.h), so a radius_cm here would be refused as an unknown key.
    if (const toml::table* collision = r.Section("collision"))
        if (const auto enabled = r.Bool(*collision, "enabled")) p.collision.enabled = *enabled;
    if (const toml::table* sea = r.Section("sea"))
        if (const auto hide = r.Bool(*sea, "hide")) p.seaOff = *hide;
    if (const toml::table* screen = r.Section("screen"))
        if (const auto desktop = r.Bool(*screen, "desktop_size")) p.desktopSize = *desktop;
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = uht::profile::EngineDefaultsSource(dir, exeName);
    return p;
}

}  // namespace uht::lionhead::profile
