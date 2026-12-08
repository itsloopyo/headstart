// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <memory>
#include <mutex>
#include <string>

#include <cameraunlock/protocol/udp_receiver.h>
#include <cameraunlock/tracking/tracking_mode.h>

#include "config.h"
#include "pose_applier.h"

// One head tracker per local player, so split screen can turn each half with its
// own player's head: player n listens on UdpPort + n. Player one's port opens
// at load; the others open the first time that player has a frame to draw.
namespace uht::view {

// What player `player`'s session (0 for player one) takes from `config`: the lean limits,
// and the Accela stage on at config.accela when AccelaPlayers lists that player.
SessionTuning SessionTuningFor(const Config& config, int player);

// The line naming the players AccelaPlayers lists past the first `trackers`, which this game
// has no tracker for; empty when it lists none.
std::string UntrackedSmoothingLine(const Config& config, int trackers);

class Trackers {
public:
    static constexpr int kMaxPlayers = 4;

    // `players` is how many local players the game can have, 1 to kMaxPlayers: a backend
    // that draws split screen passes its count.
    explicit Trackers(const Config& config, int players = 1);

    // Player `player`'s session, its port opened on first use. Throws for a player past
    // the game's count.
    Session& Of(int player);

    // Every open session to the next mode; returns it.
    cameraunlock::TrackingMode CycleMode();
    // Every open session to `mode`.
    void SetMode(cameraunlock::TrackingMode mode);
    // An edited config's modes, smoothing, lean limits, collision, data freshness
    // and light multiplier, at once. UdpPort stays (config::ReadAgain keeps the
    // port read at load); hotkeys::Rebind takes the keys.
    void Apply(const Config& config);

private:
    struct Player {
        std::unique_ptr<cameraunlock::UdpReceiver> receiver;
        std::unique_ptr<Session> session;
    };
    void Open(int player);

    Config config_;
    int count_;
    std::mutex lock_;
    std::array<Player, kMaxPlayers> players_;
};

}  // namespace uht::view
