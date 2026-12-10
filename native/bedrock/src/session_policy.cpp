// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "session_policy.h"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

#include "cameraunlock/logging/file_log.h"
#include "cameraunlock/memory/safe_memory.h"
#include "discovery/session_access.h"
#include "memory_probe.h"
#include "session_reason.h"

namespace uht::bedrock::session {
namespace {

using memory::IsReadable;

// Reading the whole chain a few times a second is plenty; a game rule cannot
// change faster than a packet arrives.
constexpr std::uint64_t kPollIntervalMs = 200;
// Polls further apart than this are not one run: the camera was not set up in
// between (a menu outside any world, a load), so the world may be another one.
constexpr std::uint64_t kPollGapMs = 1000;

// A player list longer than this is not a player list.
constexpr std::uint64_t kMaxPlausiblePlayers = 4096;

// A rule vector longer than this is not one.
constexpr std::size_t kMaxRules = 1024;

struct AccessCache {
    discovery::ModuleImage Image;
    const void* ClientVtable = nullptr;
    const void* LevelVtable = nullptr;
    const void* ServerVtable = nullptr;
    // The vtable slots the game reads game rules through, found at load.
    std::vector<discovery::RulesGetter> Rules;
    // Every inlined HitResult miss and every use of a HitResult getter, found
    // at load.
    discovery::HitEvidence Hits;
    // Every read of a getter's result as a count, found at load.
    std::vector<discovery::CountRead> Counts;
    discovery::ClientAccess Client;
    discovery::LevelAccess Level;
    // Member 0 when this build's level has no usable getter pair for its pick.
    discovery::HitResultAccess HitResult;
    std::uint32_t LocalServer = 0;
    bool ClientValid = false;
    bool LevelValid = false;
    bool ServerValid = false;
};

AccessCache g_access;

// LevelRendererPlayer's IClientInstance member, from the camera layout.
std::uint32_t g_clientInstanceOffset = 0;
// False when the profile records the game has no anti-cheat: PvP is let through.
bool g_pvpHolds = true;

std::uint64_t g_lastPollAt = 0;
// Why the pose is held off, or empty when it applies, as of the last poll.
const char* g_held = kHeldNotInWorld;
Confirmation g_confirmation;

// The session inputs last logged, so the line is written on change rather than
// on every poll. Cleared with the confirmation on leaving a world.
struct LoggedInputs {
    std::uint64_t Players = 0;
    bool Pvp = false;
    bool Remote = false;
};
LoggedInputs g_loggedInputs;

// Reads a pointer-sized member, or nothing when the slot is not there.
void* MemberPointer(void* object, std::uint32_t byteOffset) {
    if (object == nullptr) {
        return nullptr;
    }
    const auto slot = static_cast<unsigned char*>(object) + byteOffset;
    if (!IsReadable(slot, sizeof(void*))) {
        return nullptr;
    }
    void* value = nullptr;
    return cameraunlock::memory::SafeRead(reinterpret_cast<std::uintptr_t>(slot), value) ? value : nullptr;
}

using ObjectGetter = void*(__fastcall*)(void*);

// Where a vtable sits in the executable, as an offset from its base, for the
// log of a build the access rules reject.
std::uintptr_t ImageOffset(const void* address) {
    return reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(g_access.Image.Base);
}

// The log line for a decision the gate has changed to.
void Announce(Reason reason) {
    switch (reason) {
        case Reason::Allowed:
            cameraunlock::logging::Line("[session] head tracking allowed in this world.");
            break;
        case Reason::PvpCombat:
            cameraunlock::logging::Line("[session] PvP is on with other players here; head tracking held off.");
            break;
        case Reason::NotInWorld:
            break;
    }
}

// The objects the verdict is read from. Present only in a world that has
// finished joining.
struct WorldHandles {
    void* ClientInstance;
    void* Level;
    void* LocalPlayer;
    void* Data;
};

std::optional<bool> ReadBool(void* object, std::uint32_t offset) {
    if (object == nullptr) {
        return std::nullopt;
    }
    const auto at = static_cast<const unsigned char*>(object) + offset;
    unsigned char value = 0;
    if (!IsReadable(at, 1) || !cameraunlock::memory::SafeRead(reinterpret_cast<std::uintptr_t>(at), value) || value > 1) {
        return std::nullopt;
    }
    return value != 0;
}

// The level the client instance holds, through the chain its level getter
// reads, while that level is live; vtables unchecked.
void* HeldLevel(void* clientInstance) {
    const discovery::ClientAccess& access = g_access.Client;
    void* const owner = MemberPointer(clientInstance, access.LevelOwner);
    void* const reference = MemberPointer(owner, access.LevelReference);
    if (ReadBool(reference, access.LevelHeld) != true ||
        ReadBool(MemberPointer(reference, access.LevelLive), 0) != true) {
        return nullptr;
    }
    return MemberPointer(reference, access.Level);
}

void* CallLocalPlayerGetter(void* clientInstance) {
    const auto getLocalPlayer = reinterpret_cast<ObjectGetter>(
        const_cast<unsigned char*>(g_access.Image.Base) + g_access.Client.LocalPlayerGetter);
    return getLocalPlayer(clientInstance);
}

// Reads this client's access off its vtable when the vtable is a new one.
void RevalidateClient(const void* clientVtable) {
    if (clientVtable == g_access.ClientVtable) {
        return;
    }
    g_access.ClientVtable = clientVtable;
    g_access.ClientValid = discovery::ResolveClientAccess(g_access.Image, clientVtable, g_access.Client);
    g_access.LevelVtable = nullptr;
    g_access.ServerVtable = nullptr;
    cameraunlock::logging::Line("[session] client access %s (vtable at +0x%llX).",
        g_access.ClientValid ? "validated" : "unsupported; tracking disabled before calling game functions",
        static_cast<unsigned long long>(ImageOffset(clientVtable)));
}

// Reads this level's access and its pick off its vtable when the vtable is a
// new one.
void RevalidateLevel(const void* levelVtable) {
    if (levelVtable == g_access.LevelVtable) {
        return;
    }
    g_access.LevelVtable = levelVtable;
    g_access.LevelValid = discovery::ResolveLevelAccess(
        g_access.Image, levelVtable, g_access.Client, g_access.Rules, g_access.Counts, g_access.Level);
    g_access.HitResult = {};
    if (g_access.LevelValid) {
        const discovery::RuleLayout& rules = g_access.Level.Rules;
        cameraunlock::logging::Line(
            "[session] game rules at level data +0x%X: %u-byte rules, name +0x%X (length +0x%X, capacity +0x%X, "
            "inline below %u), type +0x%X (bool is %u), value +0x%X; the player list's count at +0x%X.",
            rules.Vector, rules.Stride, rules.NameAt, rules.Name.SizeAt, rules.Name.CapacityAt, rules.Name.InlineBelow,
            rules.TypeAt, rules.BoolType, rules.ValueAt, g_access.Level.PlayerCountAt);
    }
    if (g_access.LevelValid &&
        !discovery::ResolveHitResult(g_access.Image, levelVtable, g_access.Hits, g_access.HitResult)) {
        g_access.HitResult = {};
        cameraunlock::logging::Line(
            "[aim] the level's hit result was not read (the log above says which step); in this level the "
            "crosshair is placed at the reticle distance and the lean is not kept out of blocks.");
    } else if (g_access.LevelValid) {
        cameraunlock::logging::Line("[aim] the level's hit result at level +0x%X, %u bytes, confirmed by the "
                                    "pick getter's callers.",
                                    g_access.HitResult.Member, g_access.HitResult.Bytes);
    }
    cameraunlock::logging::Line("[session] level access %s (vtable at +0x%llX).",
        g_access.LevelValid ? "validated" : "unsupported; tracking disabled",
        static_cast<unsigned long long>(ImageOffset(levelVtable)));
}

bool ResolveWorld(void* self, WorldHandles& out) {
    if (self == nullptr) {
        return false;
    }
    void* const clientInstance =
        MemberPointer(self, g_clientInstanceOffset);
    if (clientInstance == nullptr) {
        return false;
    }

    const void* clientVtable = MemberPointer(clientInstance, 0);
    if (!clientVtable) {
        return false;
    }
    if (!g_access.Image.Base && !discovery::MapRunningImage(g_access.Image)) {
        return false;
    }
    RevalidateClient(clientVtable);
    if (!g_access.ClientValid) {
        return false;
    }
    void* const level = HeldLevel(clientInstance);
    const void* levelVtable = MemberPointer(level, 0);
    if (!levelVtable) {
        return false;
    }
    RevalidateLevel(levelVtable);
    if (!g_access.LevelValid ||
        ReadBool(MemberPointer(level, g_access.Level.DataReference), 0) != true) {
        return false;
    }
    void* data = MemberPointer(level, g_access.Level.Data);
    if (!data) {
        return false;
    }

    // The local player only exists once StartGamePacket has been handled, and
    // that matters for correctness rather than tidiness: before it arrives the
    // pvp rule still holds its registration default of false, so reading it
    // early would report "no PvP" and switch tracking ON in a PvP session.
    const auto localReference =
        static_cast<const unsigned char*>(clientInstance) + g_access.Client.LocalPlayerReference;
    if (!IsReadable(localReference, g_access.Client.LocalPlayerReferenceBytes)) {
        return false;
    }
    out = {clientInstance, level, nullptr, data};
    return true;
}

// Size of the tab list, or nothing when it does not look like one. Includes
// the local player, so a solo session reads 1.
std::optional<std::uint64_t> ReadPlayerCount(void* level) {
    void* const playerList = MemberPointer(level, g_access.Level.PlayerList);
    if (playerList == nullptr) {
        return std::nullopt;
    }
    const auto sizeField = static_cast<unsigned char*>(playerList) + g_access.Level.PlayerCountAt;
    std::uint64_t players = 0;
    if (!IsReadable(sizeField, sizeof(std::uint64_t)) ||
        !cameraunlock::memory::SafeRead(reinterpret_cast<std::uintptr_t>(sizeField), players)) {
        return std::nullopt;
    }
    if (players == 0 || players > kMaxPlausiblePlayers) {
        return std::nullopt;
    }
    return players;
}

// The `pvp` game rule, laid out as the game's own rule reads lay it out, or
// nothing when the rule vector does not read as one or holds other than
// exactly one bool rule of that name.
std::optional<bool> ReadPvpEnabled(void* data) {
    const discovery::RuleLayout& layout = g_access.Level.Rules;
    const auto begin = static_cast<unsigned char*>(MemberPointer(data, layout.Vector));
    const auto end = reinterpret_cast<std::uintptr_t>(
        MemberPointer(data, layout.Vector + static_cast<std::uint32_t>(sizeof(void*))));
    const auto start = reinterpret_cast<std::uintptr_t>(begin);
    const std::size_t stride = layout.Stride;
    if (!begin || end <= start || end - start > kMaxRules * stride || (end - start) % stride != 0 ||
        !IsReadable(begin, static_cast<std::size_t>(end - start))) {
        return std::nullopt;
    }
    std::vector<unsigned char> rules(static_cast<std::size_t>(end - start));
    if (!cameraunlock::memory::SafeCopy(rules.data(), start, rules.size())) {
        return std::nullopt;
    }
    std::optional<bool> found;
    for (std::size_t offset = 0; offset < rules.size(); offset += stride) {
        const auto rule = rules.data() + offset;
        std::uint64_t length, capacity;
        std::memcpy(&length, rule + layout.NameAt + layout.Name.SizeAt, sizeof(length));
        std::memcpy(&capacity, rule + layout.NameAt + layout.Name.CapacityAt, sizeof(capacity));
        if (length != 3 || capacity < length) {
            continue;
        }
        char name[3] = {};
        if (capacity < layout.Name.InlineBelow) {
            std::memcpy(name, rule + layout.NameAt, sizeof(name));
        } else {
            std::uintptr_t out = 0;
            std::memcpy(&out, rule + layout.NameAt, sizeof(out));
            if (!out || !IsReadable(reinterpret_cast<const void*>(out), sizeof(name)) ||
                !cameraunlock::memory::SafeCopy(name, out, sizeof(name))) {
                continue;
            }
        }
        if (std::memcmp(name, "pvp", 3) != 0) {
            continue;
        }
        if (found.has_value() || rule[layout.TypeAt] != layout.BoolType || rule[layout.ValueAt] > 1) {
            return std::nullopt;
        }
        found = rule[layout.ValueAt] != 0;
    }
    return found;
}

std::optional<bool> ReadRemote(const WorldHandles& world) {
    const auto multiplayer = ReadBool(world.Data, g_access.Level.MultiplayerFlag);
    const auto secondary = ReadBool(world.ClientInstance, g_access.Client.PrimaryFlag);
    if (!multiplayer.has_value() || !secondary.has_value()) {
        return std::nullopt;
    }
    if (!*multiplayer) {
        return false;
    }
    if (*secondary) {
        return true;
    }
    void* game = MemberPointer(world.ClientInstance, g_access.Client.Game);
    if (!game) {
        return std::nullopt;
    }
    auto server = static_cast<unsigned char*>(game) + g_access.Client.ServerInterface;
    const void* vtable = MemberPointer(server, 0);
    if (!vtable) {
        return std::nullopt;
    }
    if (vtable != g_access.ServerVtable) {
        g_access.ServerVtable = vtable;
        g_access.ServerValid = discovery::ResolveServerAccess(
            g_access.Image, vtable, g_access.Client.ServerSlot, g_access.LocalServer);
        cameraunlock::logging::Line("[session] server access %s (vtable at +0x%llX).",
            g_access.ServerValid ? "validated" : "unsupported; tracking disabled",
            static_cast<unsigned long long>(ImageOffset(vtable)));
    }
    if (!g_access.ServerValid || !IsReadable(server + g_access.LocalServer, sizeof(void*))) {
        return std::nullopt;
    }
    return MemberPointer(server, g_access.LocalServer) == nullptr;
}

// All three inputs are logged, not just the verdict. When the roster reads 1,
// `remote` is the only thing deciding the outcome, and a report saying
// "tracking stayed on" is unactionable without knowing which input said so.
void LogInputsOnChange(std::uint64_t players, bool pvpEnabled, bool remote) {
    if (players == g_loggedInputs.Players && pvpEnabled == g_loggedInputs.Pvp && remote == g_loggedInputs.Remote) {
        return;
    }
    g_loggedInputs = {players, pvpEnabled, remote};
    cameraunlock::logging::Line("[session] players=%llu pvp=%s remote=%s",
                                static_cast<unsigned long long>(players),
                                pvpEnabled ? "on" : "off", remote ? "yes" : "no");
}

Reason EvaluateWorld(const WorldHandles& world) {
    const std::optional<std::uint64_t> players = ReadPlayerCount(world.Level);
    if (!players.has_value()) {
        return Reason::NotInWorld;
    }

    const std::optional<bool> pvpEnabled = ReadPvpEnabled(world.Data);
    if (!pvpEnabled.has_value()) {
        return Reason::NotInWorld;
    }

    // The remote check is a second positive: its false also covers menus and a
    // LAN-hosted world, so it is never read as proof of safety on its own.
    const auto remote = ReadRemote(world);
    if (!remote.has_value()) {
        return Reason::NotInWorld;
    }

    LogInputsOnChange(*players, *pvpEnabled, *remote);

    if (!*pvpEnabled) {
        return Reason::Allowed;
    }
    return (*players >= 2 || *remote) ? Reason::PvpCombat : Reason::Allowed;
}

// The walk reads the game's memory only through probes that answer no for
// memory that is not there, and the access rules read only the image's own
// code and read-only data, so nothing here needs a guard: a world not in the
// shape the profile describes reads as "not in a world" and closes the gate.
// The local player getter is the game's, and is called on a client instance
// whose vtable the walk just validated.
Reason Evaluate(void* self) {
    WorldHandles world;
    if (!ResolveWorld(self, world)) {
        return Reason::NotInWorld;
    }
    world.LocalPlayer = CallLocalPlayerGetter(world.ClientInstance);
    if (world.LocalPlayer == nullptr) {
        return Reason::NotInWorld;
    }
    return EvaluateWorld(world);
}

// The level `self` renders, by the chain ResolveWorld validated, without the
// virtual calls: this runs every frame.
void* LevelOf(void* self) {
    if (!g_access.ClientValid || !g_access.LevelValid) {
        return nullptr;
    }
    void* const clientInstance = MemberPointer(self, g_clientInstanceOffset);
    if (MemberPointer(clientInstance, 0) != g_access.ClientVtable) {
        return nullptr;
    }
    void* const level = HeldLevel(clientInstance);
    return MemberPointer(level, 0) == g_access.LevelVtable ? level : nullptr;
}

bool CopyHitResult(void* self, unsigned char* out, discovery::HitLayout& layout) {
    __try {
        void* const level = LevelOf(self);
        if (level == nullptr || g_access.HitResult.Member == 0) {
            return false;
        }
        const void* const hit = MemberPointer(level, g_access.HitResult.Member);
        const std::size_t bytes = g_access.HitResult.Layout.Bytes();
        if (hit == nullptr || !IsReadable(hit, bytes)) {
            return false;
        }
        CU_SEH_MEMCPY(out, hit, bytes);
        layout = g_access.HitResult.Layout;
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

}  // namespace

bool HitResult(void* self, unsigned char (&out)[camera::kHitBytesMax], discovery::HitLayout& layout) {
    return CopyHitResult(self, out, layout);
}

void* LocalPlayer(void* self) {
    if (!g_access.ClientValid) {
        return nullptr;
    }
    void* const clientInstance = MemberPointer(self, g_clientInstanceOffset);
    if (clientInstance == nullptr || MemberPointer(clientInstance, 0) != g_access.ClientVtable) {
        return nullptr;
    }
    return CallLocalPlayerGetter(clientInstance);
}

bool IsClientInstance(void* clientInstance) {
    return g_access.ClientVtable != nullptr && MemberPointer(clientInstance, 0) == g_access.ClientVtable;
}

void Init(std::uint32_t clientInstanceOffset, std::vector<discovery::RulesGetter> rules,
          discovery::HitEvidence hits, std::vector<discovery::CountRead> counts, bool pvpHolds) {
    g_clientInstanceOffset = clientInstanceOffset;
    g_pvpHolds = pvpHolds;
    g_access.Rules = std::move(rules);
    g_access.Hits = std::move(hits);
    g_access.Counts = std::move(counts);
}

const char* HeldBy(void* self) {
    const std::uint64_t now = GetTickCount64();
    if (now - g_lastPollAt < kPollIntervalMs) {
        return g_held;
    }
    const bool afterGap = now - g_lastPollAt > kPollGapMs;
    g_lastPollAt = now;

    const Reason reason = AfterPvpRule(Evaluate(self), g_pvpHolds);
    if (reason == Reason::NotInWorld || afterGap) {
        g_loggedInputs = {};
    }
    const Confirmation::Step step = g_confirmation.Next(reason, afterGap);
    if (step.announce) {
        Announce(reason);
    }
    return g_held = step.held;
}

}  // namespace uht::bedrock::session
