// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <mutex>
#include <optional>
#include <string>

#include "paths.h"
#include "stereo_packing.h"

// The player's 3D settings. Headstart keeps them for every game at once in stereo.settings, among the
// games' own files (paths.h) because that is the one folder of Headstart's a game in Flatpak sees, and
// writes it whenever one changes. A game reads it again when it does, so the switch and the sliders
// work while the game runs. No file is 3D off.
namespace uht::stereo {

struct Settings {
    bool enabled = false;
    Output output = Output::HalfSideBySide;
    // Percent of the picture's width between the eyes' pictures of the far distance.
    double depth = 2.0;
    // How many times the game's own distance the screen sits at: more brings more out of it.
    double popOut = 1.0;
    // Percent of the picture's width between the eyes' pictures of the HUD. Below 0 is in front of the screen.
    double hudDepth = 0.0;
    bool swapEyes = false;

    bool operator==(const Settings&) const = default;
};

inline constexpr double kMinDepth = 0.2, kMaxDepth = 6.0;
inline constexpr double kMinPopOut = 0.2, kMaxPopOut = 4.0;
inline constexpr double kMinHudDepth = -2.0, kMaxHudDepth = 2.0;

// Reads the file's text. Throws std::runtime_error naming the line for anything it does not know
// or that is out of range: Headstart writes the file, so that is a fault and not a player's typo.
Settings Parse(const std::string& text);

// The file for this process's backend: `place`'s folder.
std::wstring SettingsFile(const paths::Place& place);

// Reads the file when it changes. Any thread.
class SettingsWatch {
public:
    explicit SettingsWatch(std::wstring file) : file_(std::move(file)) {}
    // The settings now. The file is looked at no more than four times a second. One that cannot be
    // read leaves the settings as they were and is logged once.
    Settings Now();
    const std::wstring& File() const { return file_; }

private:
    struct Stamp {
        bool present = false;
        unsigned long long written = 0;
        unsigned long long size = 0;
        bool operator==(const Stamp&) const = default;
    };
    Stamp Look() const;
    void Read();

    std::wstring file_;
    std::mutex lock_;
    Settings settings_;
    std::optional<Stamp> seen_;
    ULONGLONG lookedAt_ = 0;
    std::string said_;
};

}  // namespace uht::stereo
