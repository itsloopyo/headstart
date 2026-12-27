// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image.h"

// Whose server the game is on, as the engine has it: how far its client has signed on, and the kind of address its channel to
// the server has. A game that is its own server talks to itself through a queue in memory, whose address is of a kind of its own.
namespace uht::source {

// The two fields lie in the client's state: at an address of their own, or in what `holder` points at.
struct ConnectionFields {
    Va holder = 0;
    Va signon = 0, channel = 0;  // addresses, or distances from what `holder` points at
    Va channelVtable = 0;
    std::uint32_t address = 0;  // in the channel, the kind first
};

// `methods` are IVEngineClient's, `isInGame` the one that holds the signon state against 6. channelVtable 0 with the reason in `why`.
ConnectionFields FindConnection(const Image& engine, const std::vector<Va>& methods, Va isInGame, std::string& why);

enum class Server {
    None,      // not on a server and not on the way to one
    Own,       // this process's
    Unsettled, // on the way to one, which can be any
    Others,    // another's, or one that cannot be told
};

// Any thread. It reads and calls nothing.
Server ServerOf(const ConnectionFields& at);

inline bool Allows(Server s) { return s == Server::None || s == Server::Own; }

}  // namespace uht::source
