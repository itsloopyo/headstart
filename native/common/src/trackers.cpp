// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "trackers.h"

#include "game_fov.h"

#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

namespace uht::view {
namespace {
namespace log = ::cameraunlock::logging;

void LogUntracked(const Config& config, int players) {
    const std::string line = UntrackedSmoothingLine(config, players);
    if (!line.empty()) log::Line("%s", line.c_str());
}
}

SessionTuning SessionTuningFor(const Config& config, int player) {
    SessionTuning t;
    t.position = config.position;
    t.accela = config.Smooths(player);
    t.accelaAmount = config.accela;
    return t;
}

std::string UntrackedSmoothingLine(const Config& config, int trackers) {
    std::string players;
    int count = 0;
    for (int i = trackers; i < 8; ++i) {
        if (!config.Smooths(i)) continue;
        players += (count++ == 0 ? "" : ", ") + std::to_string(i + 1);
    }
    if (count == 0) return {};
    return "smoothing: " + std::string(count == 1 ? "player " : "players ") + players +
           (count == 1 ? " has" : " have") + " no tracker in this game; Headstart's list is for every game";
}

Trackers::Trackers(const Config& config, int players) : config_(config), count_(players) {
    if (players < 1 || players > kMaxPlayers)
        throw std::invalid_argument("a game has 1 to " + std::to_string(kMaxPlayers) + " local players, not " + std::to_string(players));
    if (config.udp_port + players - 1 > 65535)
        throw std::runtime_error("UdpPort " + std::to_string(config.udp_port) + " leaves no port for each of this game's " +
                                 std::to_string(players) + " players");
    SetAimMode(config.AimMode());
    if (!WorldSpaceYawPinned()) SetWorldSpaceYaw(config.world_space_yaw);
    SetCollision(config.collision_enabled, config.lean_clamp.release_smoothing);
    SetDataFreshnessMs(config.data_freshness_ms);
    SetLightMultiplier(config.light.multiplier);
    SetGameFov(config.game_fov);
    LogUntracked(config, count_);
    Open(0);
}

void Trackers::Open(int player) {
    Player& p = players_[player];
    const int port = config_.udp_port + player;
    p.receiver = std::make_unique<cameraunlock::UdpReceiver>();
    p.receiver->SetLog([player](const std::string& m) { log::Line("udp: player %d: %s", player + 1, m.c_str()); });
    // False only says the port was busy this instant; the receiver keeps retrying it.
    p.receiver->Start(static_cast<std::uint16_t>(port));
    p.session = std::make_unique<Session>(*p.receiver);
    p.session->Request(SessionTuningFor(config_, player));
    p.session->TakeRequest();
    p.session->SetMode(player == 0 ? cameraunlock::DecodeTrackingMode(config_.rotation_enabled, config_.position_enabled).value()
                                   : players_[0].session->GetMode());
    if (player > 0) log::Line("player %d: listening for a tracker on UDP port %d", player + 1, port);
}

Session& Trackers::Of(int player) {
    if (player < 0 || player >= count_)
        throw std::out_of_range("player " + std::to_string(player + 1) + ": this game has " + std::to_string(count_) +
                                " local players");
    std::lock_guard<std::mutex> held(lock_);
    if (!players_[player].session) Open(player);
    return *players_[player].session;
}

void Trackers::SetMode(cameraunlock::TrackingMode mode) {
    std::lock_guard<std::mutex> held(lock_);
    for (Player& p : players_)
        if (p.session) p.session->SetMode(mode);
}

void Trackers::Apply(const Config& config) {
    bool listChanged;
    {
        std::lock_guard<std::mutex> held(lock_);
        listChanged = config.smoothed_players != config_.smoothed_players;
        config_ = config;
        for (int i = 0; i < kMaxPlayers; ++i)
            if (players_[i].session) players_[i].session->Request(SessionTuningFor(config, i));
    }
    if (listChanged) LogUntracked(config, count_);
    SetAimMode(config.AimMode());
    SetMode(cameraunlock::DecodeTrackingMode(config.rotation_enabled, config.position_enabled).value());
    if (!WorldSpaceYawPinned()) SetWorldSpaceYaw(config.world_space_yaw);
    SetCollision(config.collision_enabled, config.lean_clamp.release_smoothing);
    SetDataFreshnessMs(config.data_freshness_ms);
    if (config.light.multiplier != LightMultiplier())
        log::Line("light: carried lights now turn %.2fx the head's turn", config.light.multiplier);
    SetLightMultiplier(config.light.multiplier);
    SetGameFov(config.game_fov);
}

cameraunlock::TrackingMode Trackers::CycleMode() {
    std::lock_guard<std::mutex> held(lock_);
    const cameraunlock::TrackingMode mode = players_[0].session->CycleMode();
    for (int i = 1; i < kMaxPlayers; ++i)
        if (players_[i].session) players_[i].session->SetMode(mode);
    return mode;
}

}  // namespace uht::view
