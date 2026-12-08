// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "once_log.h"
#include "profile.h"
#include "runtime.h"
#include "unity_engine.h"

// [widescreen]: the bars a game draws itself to hold its picture to one aspect, turned off so
// the picture fills a wider screen. Unity's Camera.fieldOfView is vertical, so a camera that
// draws the whole screen is wider at the same height. A camera held to a part of the screen
// leaves the rest undrawn under the bars, so they stay on until the player's camera draws it all.
namespace uht::unity {

class Widescreen {
public:
    // The feature line's reason while the Widescreen setting is off.
    static constexpr const char* kOffInSettings = "Widescreen is off for this game, so the game's bars stay";

    // Throws naming what this build lacks to turn a Behaviour off. `on` is the Widescreen
    // setting at start.
    Widescreen(Runtime& rt, const Engine& engine, const profile::Widescreen& section, const Runtime::Roots& roots, bool on);

    // Every frame, with the Widescreen setting as last read: while it is on and the player's
    // camera draws the whole screen, turns off each bar that reads on; otherwise turns back on
    // those it turned off. Logs what the camera draws of the screen whenever that changes.
    void Frame(il::Object* camera, bool on);
    // Turns back on every bar Frame turned off that is still there.
    void Restore();

private:
    void TurnOff(std::size_t i);
    // Whether the bars may go: the camera is known and draws the whole screen.
    bool Fills(il::Object* camera);

    Runtime& rt_;
    const Engine& engine_;
    const profile::Widescreen& section_;
    const Runtime::Roots& roots_;
    bool on_;
    OnceLog once_;
    il::Class* behaviour_;
    const il::Method* enabledGet_;
    const il::Method* enabledSet_;
    const il::Method* screenWidth_;
    const il::Method* screenHeight_;
    const il::Method* pixelWidth_;
    const il::Method* pixelHeight_;
    const il::Method* targetTexture_;
    // What each bar's path last read as unreadable, so the log line is built only when it changes.
    std::vector<std::string> unreadable_;
    // A bar turned off, held by a GC handle so the pointer stays good after the game destroys it.
    struct Off {
        il::Object* bar;
        std::uint32_t handle;
    };
    std::vector<Off> off_;
    // The last decision, kept while the screen reads too small to judge.
    bool fills_ = false;
    bool saidNoCamera_ = false;
    // What the screen line last said.
    struct Said {
        il::Object* camera = nullptr;
        int screenW = 0, screenH = 0, cameraW = 0, cameraH = 0;
        bool texture = false;
        bool operator==(const Said&) const = default;
    };
    Said said_;
};

}  // namespace uht::unity
