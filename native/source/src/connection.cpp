// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "connection.h"

#include <Windows.h>

#include <optional>

namespace uht::source {
namespace {

// The engine's signon states, from none to a change of level, and its kind of address for the queue in memory.
constexpr std::uint32_t kNone = 0, kChallenge = 1, kChangeLevel = 7;
constexpr std::uint32_t kLoopback = 1;

// The game's own thread may free what is read here.
template <class T>
std::optional<T> Peek(Va at) {
    T value{};
    SIZE_T read = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), &value, sizeof value, &read) || read != sizeof value) return std::nullopt;
    return value;
}

}  // namespace

Server ServerOf(const ConnectionFields& at) {
    if (!at.channelVtable) return Server::Others;
    const std::optional<Va> base = at.holder ? Peek<Va>(at.holder) : std::optional<Va>(0);
    if (!base || (at.holder && !*base)) return Server::Others;
    const auto signon = Peek<std::uint32_t>(*base + at.signon);
    if (!signon || *signon > kChangeLevel) return Server::Others;
    if (*signon == kNone) return Server::None;
    const auto channel = Peek<Va>(*base + at.channel);
    if (!channel) return Server::Others;
    if (!*channel) return *signon == kChallenge ? Server::Unsettled : Server::Others;
    if (Peek<Va>(*channel) != at.channelVtable) return Server::Others;
    return Peek<std::uint32_t>(*channel + at.address) == kLoopback ? Server::Own : Server::Others;
}

}  // namespace uht::source
