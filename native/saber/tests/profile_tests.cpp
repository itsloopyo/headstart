// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <stdexcept>
#include <string>

#include "profile.h"
#include "test_support.h"

using saber_test::Check;
namespace profile = uht::saber::profile;

namespace {

bool Throws(const char* text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

std::wstring Wide(const char* s) { return std::wstring(s, s + std::char_traits<char>::length(s)); }

}  // namespace

int main() {
    saber_test::Run("profile", [&] {
        const char* minimal = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"saber\"\n";
        const profile::Profile p = profile::Parse(minimal, "test.toml");
        Check(p.gates.menu && p.gates.loading && p.zoom.enabled && !p.menuSound && p.dialogsPass.empty() && !p.mirrors,
              "every engine gate and zoom compensation is on unless a profile turns it off");

        Check(Throws("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"saber\"\n[gates]\nmenus = false\n", "no key 'menus'"),
              "a misspelt gate throws with its name");
        Check(Throws("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the saber backend"),
              "a profile for another engine is refused");
        Check(Throws("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"saber\"\n[[follow]]\ncomponent = \"Torch\"\n",
                     "is a path into the game"),
              "a follow, which names a path into the game, is refused rather than being ignored");
        Check(Throws("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"saber\"\n[menu_sound]\ngroup = \"g\"\n", "needs a group and its closed state"),
              "a menu sound state needs both its group and its closed state");
        const char* kept = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"saber\"\n[view]\nkeep_game_fov = \"why\"\n";
        Check(profile::Parse(kept, "C:\\p\\SnowRunner.toml").keepGameFov == "why", "SnowRunner, which draws GameFov, can keep the game's own");
        Check(Throws(kept, "never draws GameFov"), "a game whose camera path draws no GameFov refuses keep_game_fov");

        const profile::Profile road = profile::Load(Wide(UHT_SABER_PROFILES), L"ROADCRAFT - RETAIL.EXE");
        Check(road.name == "RoadCraft" && road.menuSound && road.menuSound->group == "ui_menu_toggle" &&
                  road.menuSound->closed == "menu_off",
              "RoadCraft's profile loads by its exe, whatever the case");
        const profile::Profile mud = profile::Load(Wide(UHT_SABER_PROFILES), L"MudRunner.exe");
        Check(mud.name == "MudRunner" && mud.dialogsPass.size() == 1 && mud.dialogsPass[0] == "DIALOG_GAME_CHAT" &&
                  mud.hotkeys.toggle == "End, Ctrl+Shift+U" && mud.mirrors,
              "MudRunner's profile lets its chat stay up, draws its mirrors and moves the keys off the ones the game reads");
        Check(profile::Load(Wide(UHT_SABER_PROFILES), L"Unknown.exe").source.rfind("engine defaults", 0) == 0,
              "an exe no profile names gets the engine defaults");
    });
    return saber_test::Summary("profile");
}
