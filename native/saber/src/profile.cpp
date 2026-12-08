// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <filesystem>
#include <stdexcept>

namespace uht::saber::profile {
namespace {

using uht::profile::Reader;

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    // Only SnowRunner's camera path draws GameFov (crates/headstart-core/src/game_fov.rs): MudRunner
    // builds its views through d3dx9 and RoadCraft's gs engine sets no FOV.
    const bool snowRunner = std::filesystem::path(source).stem() == "SnowRunner";
    uht::profile::ReadSharedNoPath(r, "saber", "a Saber engine names nothing for the backend to read one through", p,
                                   snowRunner ? uht::profile::DrawsGameFov::Yes : uht::profile::DrawsGameFov::No);
    if (const toml::table* gates = r.Section("gates")) {
        p.gates.menu = r.Bool(*gates, "menu").value_or(p.gates.menu);
        p.gates.loading = r.Bool(*gates, "loading").value_or(p.gates.loading);
    }
    if (const toml::table* sound = r.Section("menu_sound")) {
        const auto group = r.String(*sound, "group"), closed = r.String(*sound, "closed");
        if (!group || !closed || group->empty() || closed->empty()) r.Fail("[menu_sound] needs a group and its closed state");
        p.menuSound = MenuSound{*group, *closed};
    }
    if (const toml::table* dialogs = r.Section("dialogs")) p.dialogsPass = r.Strings(*dialogs, "pass");
    if (const toml::table* mirrors = r.Section("mirrors")) p.mirrors = r.Bool(*mirrors, "enabled").value_or(p.mirrors);
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = uht::profile::EngineDefaultsSource(dir, exeName);
    return p;
}

}  // namespace uht::saber::profile
