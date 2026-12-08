// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <string>

// [[module]] unity.vrising.camera's count of the players on the server, for
// $vrising_alone: V Rising's client keeps the server's user list (ProjectM's
// UserInfoBuffer, one entry per user who has joined, with IsConnected), read
// entry by entry until the list ends.
namespace uht::unity::vrising {

// The server allows at most 128 users (UserBitMask128); a list that does not end
// by then is not a user list.
constexpr int kMaxUsers = 128;

enum class Entry { End, Connected, Away, Unreadable };

struct ServerUsers {
    bool read = false;   // the whole list was read
    int connected = 0;   // users connected now, the player included
    std::uint64_t only = 0;  // the platform id of the one user connected, when there is one
    std::string why;     // why it was not read
};

// Reads entries 0, 1, ... until `at` says the list ended. `at` sets `why` when it
// answers Unreadable and `id` (the entry's platform id) when it answers Connected.
// An empty list is not read: the player is always on it.
ServerUsers Count(const std::function<Entry(int index, std::uint64_t& id, std::string& why)>& at);

// True only when the list was read and the one user connected is the player
// (`self`, the local Steam id), so nobody on the server could be fought. Anything
// else, unread or an unknown self included, is false.
bool Alone(const ServerUsers& users, std::uint64_t self);

}  // namespace uht::unity::vrising
