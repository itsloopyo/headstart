// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "cameraunlock/ads/aim_mode.h"
#include "cameraunlock/config/config_concepts.g.h"
#include "cameraunlock/config/config_owner.h"
#include "cameraunlock/config/defaults_file.h"
#include "cameraunlock/config/head_tracking_config.h"
#include "cameraunlock/data/position_settings.h"
#include "cameraunlock/tracking/tracking_mode.h"

namespace uht {

// The fleet's canonical options, every global concept but CollisionMargin and
// CollisionChannel, which are engine data and live in the profile. LocalSmoothing and
// RemoteSmoothing are bound so the file reads as the fleet writes it, and not applied:
// Headstart smooths with Accela where its Tracker page says (accela, accela_players).
struct Config : cameraunlock::HeadTrackingConfig {
    // The five key lists and CollisionEnabled at the schema's canonical_default, as the table's
    // rows start from, so a Config made in code holds what a new file reads as.
    Config();

    // Bit n for player n + 1: accela_players as read once per file read by
    // config::ReadSmoothedPlayers, so Smooths never parses.
    std::uint8_t smoothed_players = 0;

    cameraunlock::ads::AimMode AimMode() const {
        return cameraunlock::ads::DecodeAimMode(true_free_look, free_look_marker, stock_sights);
    }

    // Whether AccelaPlayers lists the player at `index`, 0 for player one.
    bool Smooths(int index) const { return index >= 0 && index < 8 && ((smoothed_players >> index) & 1) != 0; }
};

// What a game's profile gives as that game's own default for a row. A row with
// one never follows Defaults.ini: `default` in the game's file means this value.
struct GameDefaults {
    std::string toggleKey;
    std::string cycleTrackingModeKey;
    std::string yawModeKey;
    std::string aimModeKey;
    // The game has a first-person view to switch to, so its file carries
    // FirstPersonKey; firstPersonKey is its own default for that row, given only
    // where the fleet's key clashes with one of the game's.
    bool firstPerson = false;
    std::string firstPersonKey;
    // The backend can lift this game's own frame-rate limit, so its file carries FrameRateUnlock.
    bool frameRateUnlock = false;
    // The backend can draw an FXAA pass into this game's frame, so its file carries Fxaa.
    bool fxaa = false;
    // The backend can draw this game's side mirrors from where the head is, so its file carries
    // MirrorsEnabled.
    bool mirrors = false;
    // The backend can fill a wide screen where this game would draw black bars or stretch its
    // picture, so its file carries Widescreen.
    bool widescreen = false;
    // One of this game's gates holds the pose for cutscenes alone, so its file carries
    // CutsceneTracking. Without one, cutscenesOff says why on the cutscenes feature line; a
    // backend whose own gates catch cutscenes with other things says which.
    bool cutscenes = false;
    std::string cutscenesOff = "no gate is marked cutscene, so cutscenes stay held with the other gates";
    std::optional<double> lightMultiplier;
    // Lean limits in metres, for a game whose view takes less lean than the fleet's.
    std::optional<double> limitX, limitY, limitYDown, limitZ, limitZBack;
};

}  // namespace uht

// The game's own UniversalHeadTracking.<exe stem>.ini beside the backend DLL, in
// cameraunlock-core's canonical format. A row set to `default` follows
// Defaults.ini, the fleet's file of player-wide values, or the game's profile
// where it gives that row a default of its own.
namespace uht::config {

// The settings file of the game this runs in, for a backend DLL in `dir`: where uht::paths
// puts it. Throws std::runtime_error for a refused data-dir file.
std::wstring GameFile(const std::wstring& dir);

// Reads or creates the game's file in `dir`. Call once, with the log open.
Config Load(const std::wstring& dir, const GameDefaults& game);
// The same for a named file and Defaults.ini, for tests.
Config LoadAt(const std::wstring& path, const GameDefaults& game, cameraunlock::config::DefaultsFile defaults);

// Sets smoothed_players from accela_players with core's PlayerListCodec. Load and the
// watcher call it. Throws std::logic_error, after logging it, for a list the codec refuses,
// which the table has already read with that codec, so only a bug gets one here.
void ReadSmoothedPlayers(Config& config);

// The watcher's step: when the game's file or Defaults.ini changed since the last read (its
// write time, or its file ID, change time or size: two writes in one clock tick share a write
// time), reads them again, logs what it read and hands it to `apply`, then to every Listen
// callback. UdpPort keeps the value read at load. False when it applied nothing.
bool ReadAgain(const std::function<void(const Config&)>& apply);

// Runs `listener` with the config after every reread that applied, on the watcher's
// thread, after the watcher's own apply: for a backend that keeps a setting of its own
// (store it where the render thread reads it, an atomic). Any thread, any time.
void Listen(std::function<void(const Config&)> listener);

// The folders Watch waits on: the game's file's, and Defaults.ini's where Load found one.
std::vector<std::wstring> WatchedFolders();

// Wakes on a change notification for the game file's folder or Defaults.ini's, reads
// again and hands what it reads to `apply`, so an edit applies within milliseconds of
// landing and nothing is read while nothing changes. Call once, after Load. Throws
// std::runtime_error, after logging it, when a folder cannot be watched.
void Watch(std::function<void(const Config&)> apply);
// Ends Watch's thread and waits for it, for a test that loads another file after it.
void StopWatching();

// Whether CutsceneTracking is on in the file as last read: the gates marked cutscene stand
// aside. False until Load, and in a game whose file does not carry the row. Any thread.
bool CutscenesTracked();

// Saves a value a hotkey has just applied; a failed save is logged.
void SaveWorldSpaceYaw(bool world_space_yaw);
void SaveTrackingMode(cameraunlock::TrackingMode mode);
void SaveAimMode(cameraunlock::ads::AimMode mode);

}  // namespace uht::config
