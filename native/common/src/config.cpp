// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "config.h"
#include "feature_log.h"
#include "paths.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/config/config_watcher.h>
#include <cameraunlock/config/head_tracking_config_table.h>
#include <cameraunlock/config/player_list_codec.h>
#include <cameraunlock/logging/file_log.h>

namespace uht {

Config::Config() {
    namespace schema = ::cameraunlock::config::schema;
    toggle_key_name = schema::ConceptTraits<schema::Concept::ToggleKey>::kCanonicalDefault;
    cycle_tracking_mode_key_name = schema::ConceptTraits<schema::Concept::CycleTrackingModeKey>::kCanonicalDefault;
    yaw_mode_key_name = schema::ConceptTraits<schema::Concept::YawModeKey>::kCanonicalDefault;
    true_free_look_key_name = schema::ConceptTraits<schema::Concept::TrueFreeLookKey>::kCanonicalDefault;
    first_person_key_name = schema::ConceptTraits<schema::Concept::FirstPersonKey>::kCanonicalDefault;
    collision_enabled = std::string_view(schema::ConceptTraits<schema::Concept::CollisionEnabled>::kCanonicalDefault) == "true";
}

}  // namespace uht

namespace uht::config {
namespace {

namespace cfg = ::cameraunlock::config;
namespace log = ::cameraunlock::logging;
using cameraunlock::ads::AimMode;
using cfg::schema::Concept;

Config g_loaded;
// The last read's values, for what a reread changed.
Config g_lastRead;
// CutsceneTracking as the last applied read found it, for the render threads that ask.
std::atomic<bool> g_cutscenesTracked{false};
// Whether the game's file carries CutsceneTracking (GameDefaults::cutscenes), for the value lines.
bool g_cutscenesRow = false;
// UdpPort as the last read found it in the file, so a port that differs from the
// one in effect is logged once per change.
int g_portInFile = 0;
// Called after every applied reread, after the watcher's own apply.
std::mutex g_listenLock;
std::vector<std::function<void(const Config&)>> g_listeners;
// The lines the last reread logged: a slider dragged in Headstart writes about 30 times a second,
// and each reread logs only what differs from the one before, not the whole summary again.
std::vector<std::string> g_rereadLines;
// Last, so it is destroyed first: its thread reads the globals above.
std::unique_ptr<cfg::ConfigWatcher<Config>> g_watcher;

cfg::ConfigTable<Config> Table(const GameDefaults& game) {
    std::vector<Concept> concepts{Concept::UdpPort,
                                  Concept::EnableOnStartup,
                                  Concept::WorldSpaceYaw,
                                  Concept::RotationEnabled,
                                  Concept::DataFreshnessMs,
                                  Concept::LocalSmoothing,
                                  Concept::RemoteSmoothing,
                                  Concept::Accela,
                                  Concept::AccelaPlayers,
                                  Concept::PositionEnabled,
                                  Concept::TrueFreeLook,
                                  Concept::FreeLookMarker,
                                  Concept::StockSights,
                                  Concept::PositionLimitX,
                                  Concept::PositionLimitY,
                                  Concept::PositionLimitYDown,
                                  Concept::PositionLimitZ,
                                  Concept::PositionLimitZBack,
                                  Concept::CollisionEnabled,
                                  Concept::CollisionReleaseSmoothing,
                                  Concept::ToggleKey,
                                  Concept::CycleTrackingModeKey,
                                  Concept::YawModeKey,
                                  Concept::TrueFreeLookKey,
                                  Concept::LightMultiplier,
                                  Concept::GameFov};
    if (game.firstPerson) concepts.push_back(Concept::FirstPersonKey);
    if (game.frameRateUnlock) concepts.push_back(Concept::FrameRateUnlock);
    if (game.fxaa) concepts.push_back(Concept::Fxaa);
    if (game.mirrors) concepts.push_back(Concept::MirrorsEnabled);
    if (game.widescreen) concepts.push_back(Concept::Widescreen);
    if (game.cutscenes) concepts.push_back(Concept::CutsceneTracking);
    cfg::ConfigTable<Config> table = cfg::HeadTrackingConfigTableFrom(concepts, Config{});
    for (const Concept id : {Concept::WorldSpaceYaw, Concept::RotationEnabled, Concept::PositionEnabled, Concept::TrueFreeLook,
                             Concept::FreeLookMarker, Concept::StockSights})
        table.Select(id).Writable();

    if (!game.toggleKey.empty()) table.Select(Concept::ToggleKey).PerGame(game.toggleKey);
    if (!game.cycleTrackingModeKey.empty()) table.Select(Concept::CycleTrackingModeKey).PerGame(game.cycleTrackingModeKey);
    if (!game.yawModeKey.empty()) table.Select(Concept::YawModeKey).PerGame(game.yawModeKey);
    if (!game.aimModeKey.empty()) table.Select(Concept::TrueFreeLookKey).PerGame(game.aimModeKey);
    if (!game.firstPersonKey.empty()) {
        if (!game.firstPerson) throw std::logic_error("a game with no first person has no FirstPersonKey default");
        table.Select(Concept::FirstPersonKey).PerGame(game.firstPersonKey);
    }
    const auto number = [&table](Concept id, const std::optional<double>& value) {
        if (!value) return;
        char text[32];
        std::snprintf(text, sizeof text, "%g", *value);
        table.Select(id).PerGame(text);
    };
    number(Concept::LightMultiplier, game.lightMultiplier);
    number(Concept::PositionLimitX, game.limitX);
    number(Concept::PositionLimitY, game.limitY);
    number(Concept::PositionLimitYDown, game.limitYDown);
    number(Concept::PositionLimitZ, game.limitZ);
    number(Concept::PositionLimitZBack, game.limitZBack);
    return table;
}

void LogGameDefaults(const GameDefaults& game) {
    if (game.cutscenes) feature::On("cutscenes");
    else feature::Off("cutscenes", game.cutscenesOff);
    if (!game.toggleKey.empty()) log::Line("config: this game's profile defaults ToggleKey to %s", game.toggleKey.c_str());
    if (!game.cycleTrackingModeKey.empty())
        log::Line("config: this game's profile defaults CycleTrackingModeKey to %s", game.cycleTrackingModeKey.c_str());
    if (!game.yawModeKey.empty()) log::Line("config: this game's profile defaults YawModeKey to %s", game.yawModeKey.c_str());
    if (!game.aimModeKey.empty()) log::Line("config: this game's profile defaults TrueFreeLookKey to %s", game.aimModeKey.c_str());
    if (!game.firstPersonKey.empty())
        log::Line("config: this game's profile defaults FirstPersonKey to %s", game.firstPersonKey.c_str());
    const auto number = [](const char* row, const std::optional<double>& value) {
        if (value) log::Line("config: this game's profile defaults %s to %g", row, *value);
    };
    number("LightMultiplier", game.lightMultiplier);
    number("PositionLimitX", game.limitX);
    number("PositionLimitY", game.limitY);
    number("PositionLimitYDown", game.limitYDown);
    number("PositionLimitZ", game.limitZ);
    number("PositionLimitZBack", game.limitZBack);
}

template <typename... Args>
std::string Format(const char* format, Args... args) {
    const int n = std::snprintf(nullptr, 0, format, args...);
    if (n < 0) throw std::logic_error(std::string("config: cannot format the log line '") + format + "'");
    std::string text(static_cast<std::size_t>(n) + 1, '\0');
    std::snprintf(text.data(), text.size(), format, args...);
    text.resize(static_cast<std::size_t>(n));
    return text;
}

std::vector<std::string> ValueLines(const Config& c) {
    std::vector<std::string> lines;
    lines.push_back(Format("config: udpPort=%d enable=%d rotation=%d position=%d yaw=%s freshness=%d ms", c.udp_port,
                           c.enable_on_startup ? 1 : 0, c.rotation_enabled ? 1 : 0, c.position_enabled ? 1 : 0,
                           c.world_space_yaw ? "world" : "local", c.data_freshness_ms));
    if (c.smoothed_players == 0)
        lines.push_back("smoothing: none of this game's trackers are smoothed");
    else
        lines.push_back(Format("smoothing: Accela %.2f on players %s, set by HeadStart", c.accela, c.accela_players.c_str()));
    lines.push_back(c.game_fov > 0 ? Format("config: GameFov %.1f vertical degrees", c.game_fov)
                                   : std::string("config: GameFov at the game's own"));
    if (g_cutscenesRow)
        lines.push_back(c.cutscene_tracking ? "config: CutsceneTracking on, so the gates marked cutscene let the pose through, but in a VR headset only those marked conversation too"
                                            : "config: CutsceneTracking off, so cutscenes hold the pose with the other gates");
    lines.push_back(Format(
        "config: %s; lean limits x %.2f up %.2f down %.2f forward %.2f back %.2f m; collision %s, release %.2f; light %.2fx",
        cameraunlock::ads::AimModeLabel(c.AimMode()), c.position.limit_x, c.position.limit_y, c.position.limit_y_down,
        c.position.limit_z, c.position.limit_z_back, c.collision_enabled ? "on" : "off", c.lean_clamp.release_smoothing,
        c.light.multiplier));
    return lines;
}

void LogValues(const Config& c) {
    for (const std::string& line : ValueLines(c)) log::Line("%s", line.c_str());
}

// At load, and after an edit that changed either value in effect.
void LogSmoothingNotApplied(const Config& c) {
    const Config built_in;
    if (c.local_smoothing != built_in.local_smoothing || c.remote_smoothing != built_in.remote_smoothing)
        log::Line("smoothing: LocalSmoothing and RemoteSmoothing are not applied, from Defaults.ini or this game's file; "
                  "smoothing is set in HeadStart, on its Tracker page");
}

void Save(const char* rows, const std::function<void(Config&)>& change) {
    const cfg::ConfigSaveResult result = g_watcher->Owner().Save(change);
    if (result.status != cfg::ConfigSaveStatus::Saved)
        log::Line("config: %s %s: %s", rows, cfg::ConfigSaveStatusName(result.status), result.reason.c_str());
    for (const std::string& line : result.log) log::Line("config: %s", line.c_str());
}

}  // namespace

std::wstring GameFile(const std::wstring& dir) {
    const paths::Place place = paths::ForFolder(dir, paths::FromOs());
    place.MakeFolders();
    return place.Settings(paths::ExeStem());
}

Config LoadAt(const std::wstring& path, const GameDefaults& game, cfg::DefaultsFile defaults) {
    cfg::ConfigOwnerOptions<Config> options;
    options.path = path;
    options.table = Table(game);
    options.header.display_name = "Universal Head Tracking";
    options.defaults = std::move(defaults);
    g_watcher = std::make_unique<cfg::ConfigWatcher<Config>>(
        std::move(options), [](const std::string& line) { log::Line("config: %s", line.c_str()); });

    LogGameDefaults(game);
    g_cutscenesRow = game.cutscenes;
    cfg::ConfigLoadResult<Config> result = g_watcher->Load();
    for (const std::string& line : result.log) log::Line("config: %s", line.c_str());
    if (!result.reason.empty()) log::Line("config: %s", result.reason.c_str());
    log::Line("config: %s", cfg::ConfigLoadStatusName(result.status));
    ReadSmoothedPlayers(result.config);
    LogSmoothingNotApplied(result.config);
    LogValues(result.config);
    g_loaded = result.config;
    g_lastRead = result.config;
    g_cutscenesTracked = result.config.cutscene_tracking;
    g_portInFile = result.config.udp_port;
    g_rereadLines.clear();
    return result.config;
}

Config Load(const std::wstring& dir, const GameDefaults& game) {
    return LoadAt(GameFile(dir), game, cfg::DefaultsFile::PerUser());
}

void ReadSmoothedPlayers(Config& config) {
    config.smoothed_players = 0;
    const cfg::CodecParseResult<std::string> read = cfg::PlayerListCodec().Parse(config.accela_players);
    if (!read.ok()) {
        // The table reads AccelaPlayers with this codec, so this is a bug in the backend.
        const std::string why = "smoothing: AccelaPlayers '" + config.accela_players + "' is not a player list (" + read.error + ")";
        log::Line("%s", why.c_str());
        throw std::logic_error(why);
    }
    // The canonical text is single digits 1 to 8 joined by ", ".
    for (const char c : read.value)
        if (c >= '1' && c <= '8') config.smoothed_players |= static_cast<std::uint8_t>(1u << (c - '1'));
}

namespace {

// Logs what a reread read, the value lines included when it applied: only the lines the
// reread before it did not log.
void LogReread(const cfg::ConfigReloadResult<Config>& result) {
    const bool applied = result.status == cfg::ConfigReloadStatus::Applied;
    std::vector<std::string> lines;
    for (const std::string& line : result.log) lines.push_back("config: " + line);
    if (applied)
        for (std::string& line : ValueLines(*result.config)) lines.push_back(std::move(line));
    // A slider drag in Headstart rewrites the file many times a second: a reread that read
    // nothing new says nothing, not even that it read.
    bool headed = !applied;
    for (const std::string& line : lines) {
        if (std::find(g_rereadLines.begin(), g_rereadLines.end(), line) != g_rereadLines.end()) continue;
        if (!headed) log::Line("config: read again after an edit");
        headed = true;
        log::Line("%s", line.c_str());
    }
    g_rereadLines = std::move(lines);
}

// An edited UdpPort, FrameRateUnlock or MirrorsEnabled is not taken while the game runs: says so, once per change.
void LogWaitsForNextStart(const Config& c) {
    if (c.udp_port != g_portInFile && c.udp_port != g_loaded.udp_port)
        log::Line("config: UdpPort is now %d, and the tracker stays on port %d until the game next starts: HeadStart gives "
                  "every copy of a game its own port through this one file, so a running copy keeps the one it started with",
                  c.udp_port, g_loaded.udp_port);
    if (c.frame_rate_unlock != g_lastRead.frame_rate_unlock)
        log::Line("config: FrameRateUnlock is now %s, and the frame rate stays %s until the game next starts", c.frame_rate_unlock ? "on" : "off",
                  g_loaded.frame_rate_unlock ? "unlocked" : "the game's own");
    if (c.mirrors_enabled != g_lastRead.mirrors_enabled)
        log::Line("config: MirrorsEnabled is now %s, and the mirrors stay %s until the game next starts", c.mirrors_enabled ? "on" : "off",
                  g_loaded.mirrors_enabled ? "drawn from where the head is" : "as the game draws them");
}

void TellListeners(const Config& c) {
    std::vector<std::function<void(const Config&)>> listeners;
    {
        std::lock_guard<std::mutex> held(g_listenLock);
        listeners = g_listeners;
    }
    for (const auto& listener : listeners) listener(c);
}

// ReadAgain once the watcher has said the files differ from the last read, with what its
// ReloadSettled read.
bool ReadChanged(cfg::ConfigReloadResult<Config> result, const std::function<void(const Config&)>& apply) {
    const bool applied = result.status == cfg::ConfigReloadStatus::Applied;
    if (applied) ReadSmoothedPlayers(*result.config);
    LogReread(result);
    if (!applied) return false;
    Config& c = *result.config;
    if (c.local_smoothing != g_lastRead.local_smoothing || c.remote_smoothing != g_lastRead.remote_smoothing)
        LogSmoothingNotApplied(c);
    LogWaitsForNextStart(c);
    g_portInFile = c.udp_port;
    // The port in effect is the one read at load, whatever the file says now.
    c.udp_port = g_loaded.udp_port;
    g_lastRead = c;
    g_cutscenesTracked = c.cutscene_tracking;
    apply(c);
    TellListeners(c);
    return true;
}

}  // namespace

bool ReadAgain(const std::function<void(const Config&)>& apply) {
    return g_watcher->Changed() && ReadChanged(g_watcher->ReloadSettled(), apply);
}

bool CutscenesTracked() { return g_cutscenesTracked; }

void Listen(std::function<void(const Config&)> listener) {
    std::lock_guard<std::mutex> held(g_listenLock);
    g_listeners.push_back(std::move(listener));
}

std::vector<std::wstring> WatchedFolders() { return g_watcher->Folders(); }

void Watch(std::function<void(const Config&)> apply) {
    try {
        g_watcher->Start([apply = std::move(apply)](cfg::ConfigReloadResult<Config> result) { ReadChanged(std::move(result), apply); });
    } catch (const std::runtime_error& e) {
        log::Line("config: %s", e.what());
        throw;
    }
}

void StopWatching() { g_watcher->Stop(); }

void SaveWorldSpaceYaw(bool world_space_yaw) {
    Save("[General] WorldSpaceYaw", [world_space_yaw](Config& c) { c.world_space_yaw = world_space_yaw; });
}

void SaveTrackingMode(cameraunlock::TrackingMode mode) {
    const cameraunlock::TrackingModeChannels channels = cameraunlock::EncodeTrackingMode(mode);
    Save("[General] RotationEnabled and [Position] PositionEnabled", [channels](Config& c) {
        c.rotation_enabled = channels.rotation_enabled;
        c.position_enabled = channels.position_enabled;
    });
}

void SaveAimMode(AimMode mode) {
    const cameraunlock::ads::AimModeSettings s = cameraunlock::ads::EncodeAimMode(mode);
    Save("[Position] TrueFreeLook, FreeLookMarker and StockSights", [s](Config& c) {
        c.true_free_look = s.trueFreeLook;
        c.free_look_marker = s.freeLookMarker;
        c.stock_sights = s.stockSights;
    });
}

}  // namespace uht::config
