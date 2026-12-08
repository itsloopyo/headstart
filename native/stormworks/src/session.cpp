// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "session.h"

#include <Windows.h>

#include <atomic>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "discover.h"

namespace uht::stormworks::session {

namespace {

namespace log = cameraunlock::logging;

// ISteamNetworkingMessages::SendMessageToUser(identity, data, size, flags,
// channel) and ReceiveMessagesOnChannel(channel, messages, max), as virtual
// calls: the interface in RCX.
using SendFn = int (*)(void*, const void*, const void*, std::uint32_t, int, int);
using ReceiveFn = int (*)(void*, int, void**, int);
using AccessorFn = void* (*)();
using UserFn = std::int32_t (*)();

// A flat export is two instructions; this covers the longest form FlatThunkSlot reads.
constexpr std::size_t kThunkBytes = 16;
// ISteamNetworkingMessages002 has six methods.
constexpr std::size_t kInterfaceSlots = 6;

SendFn g_send = nullptr;
ReceiveFn g_receive = nullptr;
std::atomic<std::uint64_t> g_watchedSince{0};
std::atomic<std::uint64_t> g_lastTraffic{0};

int Send(void* self, const void* to, const void* data, std::uint32_t size, int flags, int channel) {
    g_lastTraffic.store(GetTickCount64(), std::memory_order_relaxed);
    return g_send(self, to, data, size, flags, channel);
}

int Receive(void* self, int channel, void** out, int max) {
    const int n = g_receive(self, channel, out, max);
    if (n > 0) g_lastTraffic.store(GetTickCount64(), std::memory_order_relaxed);
    return n;
}

FARPROC Export(HMODULE steam, const char* name) {
    FARPROC p = GetProcAddress(steam, name);
    if (!p) throw std::runtime_error(std::string("steam_api64.dll exports no ") + name);
    return p;
}

std::size_t Slot(HMODULE steam, const char* name) {
    const auto* code = reinterpret_cast<const std::uint8_t*>(Export(steam, name));
    const auto slot = found::FlatThunkSlot(code, kThunkBytes);
    if (!slot) throw std::runtime_error(std::string("steam_api64.dll's ") + name + " is not a call through the interface's vtable");
    if (*slot >= kInterfaceSlots)
        throw std::runtime_error(std::string("steam_api64.dll's ") + name + " calls vtable slot " + std::to_string(*slot) +
                                 ", past SteamNetworkingMessages002's six");
    return *slot;
}

}  // namespace

void Install() {
    HMODULE steam = GetModuleHandleW(L"steam_api64.dll");
    if (!steam) throw std::runtime_error("steam_api64.dll is not loaded in the game, so whether another player is in the session cannot be told");
    // Before SteamAPI_Init the accessor hands back no interface.
    if (reinterpret_cast<UserFn>(Export(steam, "SteamAPI_GetHSteamUser"))() == 0)
        throw std::runtime_error("the game has not initialised Steam, so whether another player is in the session cannot be told");
    const std::size_t sendSlot = Slot(steam, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser");
    const std::size_t receiveSlot = Slot(steam, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel");
    if (sendSlot == receiveSlot) throw std::runtime_error("steam_api64.dll sends and receives through one vtable slot");
    // The same per-user object the game's SteamInternal_FindOrCreateUserInterface
    // call for SteamNetworkingMessages002 returns.
    const auto accessor = reinterpret_cast<AccessorFn>(Export(steam, "SteamAPI_SteamNetworkingMessages_SteamAPI_v002"));
    void* messages = accessor();
    if (!messages) throw std::runtime_error("Steam gave no SteamNetworkingMessages002, so whether another player is in the session cannot be told");
    void** vtable = *static_cast<void***>(messages);
    cameraunlock::hooks::InstallHookOrThrow(vtable[sendSlot], reinterpret_cast<void*>(&Send), reinterpret_cast<void**>(&g_send), "SteamNetworkingMessages SendMessageToUser");
    cameraunlock::hooks::InstallHookOrThrow(vtable[receiveSlot], reinterpret_cast<void*>(&Receive), reinterpret_cast<void**>(&g_receive),
                                            "SteamNetworkingMessages ReceiveMessagesOnChannel");
    g_watchedSince.store(GetTickCount64(), std::memory_order_relaxed);
    log::Line("session: SteamNetworkingMessages002's send (slot %zu) and receive (slot %zu) are hooked; the pose is held while the game "
              "trades messages with another player and for the first %llu s",
              sendSlot, receiveSlot, static_cast<unsigned long long>(kQuietMs / 1000));
}

State Now(std::uint64_t now) {
    return StateOf(now, g_watchedSince.load(std::memory_order_relaxed), g_lastTraffic.load(std::memory_order_relaxed));
}

}  // namespace uht::stormworks::session
