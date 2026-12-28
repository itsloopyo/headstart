// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <array>
#include <cstdint>
#include <cstring>

#include "combine/eyes_size.h"
#include "test_support.h"

namespace {

using namespace uht::saber;
using saber_test::Check;

constexpr unsigned kWidth = 0x18, kMode = 0x3c;
constexpr int kBorderless = 1, kExclusive = 2;

// What stands for the game: its settings, and the size its pictures have.
std::array<std::uint8_t, 0x40> g_settings;
std::uint8_t* g_held = g_settings.data();
combine::eyes::Size::Pixels g_drawn{};
int g_remakes = 0;
bool g_changed = false;  // the player has changed a video setting

combine::eyes::Size::Pixels Window() {
    combine::eyes::Size::Pixels p;
    std::memcpy(p.data(), g_settings.data() + kWidth, sizeof p);
    return p;
}
int Mode() {
    int mode;
    std::memcpy(&mode, g_settings.data() + kMode, sizeof mode);
    return mode;
}
void SetMode(int mode) { std::memcpy(g_settings.data() + kMode, &mode, sizeof mode); }

void Remake() { g_drawn = Window(), ++g_remakes; }
void __fastcall Apply(void*) {
    if (g_changed) g_changed = false, Remake();
}

struct Game {
    explicit Game(int mode) : size(Code(), Base()) {
        const combine::eyes::Size::Pixels window{1920, 1080};
        std::memcpy(g_settings.data() + kWidth, window.data(), sizeof window);
        SetMode(mode);
        g_drawn = window, g_remakes = 0, g_changed = false;
        size.applyOriginal = &Apply;
    }
    void Frames(int count) {
        for (int i = 0; i < count; ++i) size.Apply(nullptr), size.Drawn(g_drawn);
    }
    static std::uintptr_t Base() { return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)); }
    static combine::SizeCode Code() {
        combine::SizeCode code;
        code.settings = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(&g_held) - Base());
        code.remake = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(&Remake) - Base());
        code.width = kWidth, code.mode = kMode;
        return code;
    }
    combine::eyes::Size size;
};

constexpr combine::eyes::Size::Pixels kEye{2064, 2208}, kWindow{1920, 1080};

void ThereAndBack() {
    Game game(kBorderless);
    game.Frames(100);
    Check(g_remakes == 0, "nothing is made anew without a headset");
    game.size.Want(kEye);
    game.Frames(100);
    Check(g_drawn == kEye && g_remakes == 1, "the game draws at the headset's size, made so once");
    Check(Window() == kWindow && Mode() == kBorderless, "its settings are the player's");
    game.size.Want({});
    Check(game.size.Changed(), "it is not back before its next frame");
    game.Frames(1);
    Check(g_drawn == kWindow && !game.size.Changed(), "and then draws at its window's again");
}

void SettingsInVr() {
    Game game(kBorderless);
    game.size.Want(kEye);
    game.Frames(1);
    g_changed = true;
    game.Frames(1);
    Check(g_drawn == kWindow, "a changed setting has the game draw at its window's size");
    game.Frames(100);
    Check(g_drawn == kEye && g_remakes == 3, "and it is brought to the headset's again");
}

void Alone() {
    Game game(kExclusive);
    game.size.Want(kEye);
    game.Frames(100);
    Check(g_drawn == kWindow && g_remakes == 0, "a game that has the screen to itself is left at its size");
    SetMode(kBorderless), g_changed = true;
    game.Frames(1);
    Check(g_drawn == kEye, "and takes the headset's once it is in a window");
}

}  // namespace

int main() {
    saber_test::Run("there and back", ThereAndBack);
    saber_test::Run("settings changed in VR", SettingsInVr);
    saber_test::Run("the screen to itself", Alone);
    return saber_test::Summary("eyes_size");
}
