// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// Whether another player is in the game with this one. Stormworks has PvP:
// Search and Destroy's Steam store page lists Online PvP, and a session's
// settings carry Player Damage (server64.exe's player_damage). That setting is
// the host's and is not read here, so every session with another player in it
// holds the pose.
//
// The game's traffic to other players goes through Steam: stormworks64.exe and
// server64.exe both ask steam_api64.dll for SteamNetworkingMessages002, the
// only networking interface either names, and neither imports bind, listen,
// accept, recvfrom or sendto from ws2_32.dll (ordinals 2, 13, 1, 17 and 20) or
// names them, so neither can take a connection of its own from another
// machine. The backend hooks that interface's SendMessageToUser and
// ReceiveMessagesOnChannel, and any message sent, or received, counts as
// another player there.
namespace uht::stormworks::session {

// How long a session counts as online after its last message, and how long
// after the hooks go in the backend waits before it calls a game unshared.
inline constexpr std::uint64_t kQuietMs = 10000;

enum class State { Watching, Online, Alone };

// `now`, `watchedSince` and `lastTraffic` are GetTickCount64 times;
// `lastTraffic` is 0 before the first message. A message on another thread
// can be stamped after `now` was read.
inline State StateOf(std::uint64_t now, std::uint64_t watchedSince, std::uint64_t lastTraffic) {
    const auto within = [now](std::uint64_t t) { return t >= now || now - t < kQuietMs; };
    if (lastTraffic != 0 && within(lastTraffic)) return State::Online;
    if (within(watchedSince)) return State::Watching;
    return State::Alone;
}

// Hooks the game's SteamNetworkingMessages002. Throws when steam_api64.dll is
// not loaded, the game has not initialised Steam, the flat exports are not the
// shape FlatThunkSlot reads, Steam gives no interface or a hook cannot be made.
void Install();

// The state as of `now`, for the render thread.
State Now(std::uint64_t now);

}  // namespace uht::stormworks::session
