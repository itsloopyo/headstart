// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "state.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

namespace uht::nms::state {
namespace {

namespace log = ::cameraunlock::logging;

std::uintptr_t g_base = 0;
Resolved g_found;

std::vector<std::uintptr_t> g_stateVtables;  // absolute, the play state first
std::uintptr_t g_dataBegin = 0, g_dataEnd = 0;
std::string g_described = "not read";
std::mutex g_watchLock;
std::uint64_t g_last = 0;  // what the slot held when last read
// The watcher reads the state this often.
constexpr auto kWatchEvery = std::chrono::milliseconds(250);
// A render size outside these is not one.
constexpr std::int32_t kMinWidth = 160, kMinHeight = 120, kMaxSide = 32768;
// The body's up is a unit vector; one whose squared length is outside these is
// not read as one (no-mans-sky-headtracking src/core/game_state.cpp:543).
constexpr double kMinUpSquared = 0.5, kMaxUpSquared = 1.5;
constexpr std::size_t kShipGetterReads = 0x170;

const IMAGE_SECTION_HEADER* DataSection(std::uintptr_t base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s)
        if (std::memcmp(s->Name, ".data\0\0\0", 8) == 0) return s;
    return nullptr;
}

// The class name of state `s` (StateOf), or `unknown`.
const char* StateName(int s, const char* unknown) { return s >= 0 ? g_found.states[static_cast<std::size_t>(s)].first.c_str() : unknown; }

// Which state the object at `object` is, an index into g_stateVtables, or -1.
int StateOf(std::uint64_t object) {
    if (object < g_dataBegin || object + 8 > g_dataEnd || object % 8) return -1;
    const std::optional<std::uint64_t> vt = Read<std::uint64_t>(static_cast<std::uintptr_t>(object));
    if (!vt) return -1;
    for (std::size_t i = 0; i < g_stateVtables.size(); ++i)
        if (g_stateVtables[i] == *vt) return static_cast<int>(i);
    return -1;
}

// Whether the state machine is in play: its slot (discovery's state slot)
// holds the play state. Each change is logged as it is read. An unreadable
// slot does not read.
std::optional<bool> InPlay() {
    std::lock_guard<std::mutex> hold(g_watchLock);
    const std::optional<std::uint64_t> v = Read<std::uint64_t>(g_base + *g_found.stateSlot);
    if (!v) return std::nullopt;
    const int s = StateOf(*v);
    if (*v != g_last) {
        g_last = *v;
        log::Line("state: the application state moved to %s", *v ? StateName(s, "an unknown object") : "none");
    }
    return s == 0;
}

std::optional<double> MenuOpen() {
    if (!g_found.menuPage) return std::nullopt;
    const std::uintptr_t block = Globals();
    if (!block) return std::nullopt;
    const std::optional<std::int32_t> page = Read<std::int32_t>(block + *g_found.menuPage);
    if (!page) return std::nullopt;
    // Open whenever the page is neither 0 nor 2 (the condition's own test; the
    // PDA walked it 0 -> 3 -> 4 -> 5 -> 0 across an open and close,
    // no-mans-sky-headtracking's notes "Gameplay gating").
    return (*page != 0 && *page != 2) ? 1.0 : 0.0;
}

std::optional<double> OtherPlayers() {
    if (!g_found.players) return std::nullopt;
    const std::uintptr_t block = Globals();
    if (!block) return std::nullopt;
    const Players& p = *g_found.players;
    int n = 0;
    for (std::uint32_t at = p.begin; at < p.end; at += 8) {
        const std::optional<std::uint64_t> slot = Read<std::uint64_t>(block + at);
        if (!slot) return std::nullopt;
        if (!*slot) continue;
        const std::optional<std::uint8_t> c = Read<std::uint8_t>(static_cast<std::uintptr_t>(*slot) + p.connected);
        if (!c) return std::nullopt;
        n += *c >= p.atLeast;
    }
    return n;
}

using ShipGetter = void* (*)(std::uintptr_t player);

}  // namespace

void Install(const Resolved& r, std::uintptr_t moduleBase) {
    g_base = moduleBase;
    g_found = r;
    const IMAGE_SECTION_HEADER* data = DataSection(moduleBase);
    if (!data || g_found.states.empty()) {
        g_described = data ? "no application states were found, so in_play does not read" : "the image has no .data section";
        return;
    }
    g_dataBegin = moduleBase + data->VirtualAddress;
    g_dataEnd = g_dataBegin + data->Misc.VirtualSize;
    for (const auto& [name, vt] : g_found.states) g_stateVtables.push_back(moduleBase + vt);
    if (!g_found.stateSlot) {
        g_described = "discovery did not find the state machine's slot, so in_play does not read";
        return;
    }
    char said[64];
    std::snprintf(said, sizeof(said), "the state machine's slot is RVA 0x%X", *g_found.stateSlot);
    g_described = said;
    // The gates read the state on each camera commit, and no camera commits at
    // the title or through a load, so a watcher reads it too: each move is
    // logged as it happens, which is how a load and the way into play show.
    std::thread([] {
        for (;;) {
            InPlay();
            std::this_thread::sleep_for(kWatchEvery);
        }
    }).detach();
}

std::uintptr_t Globals() {
    const std::optional<std::uint64_t> block = Read<std::uint64_t>(g_base + g_found.globals);
    return block ? static_cast<std::uintptr_t>(*block) : 0;
}

std::optional<double> Value(const std::string& name) {
    if (name == "in_play") {
        if (g_stateVtables.empty() || !g_found.stateSlot) return std::nullopt;
        const std::optional<bool> p = InPlay();
        return p ? std::optional<double>(*p ? 1.0 : 0.0) : std::nullopt;
    }
    if (name == "menu_open") return MenuOpen();
    if (name == "other_players") return OtherPlayers();
    return std::nullopt;
}

std::optional<bool> InShip() {
    if (!g_found.ship) return std::nullopt;
    const std::uintptr_t block = Globals();
    if (!block) return std::nullopt;
    // The player is a member of the globals block; the getter is called only
    // while the 0x170 bytes of it the getter reads do
    // (no-mans-sky-headtracking src/core/game_state.cpp:503-515).
    const std::uintptr_t player = block + g_found.ship->player;
    if (!cameraunlock::memory::RangeReadable(player, kShipGetterReads)) return std::nullopt;
    return reinterpret_cast<ShipGetter>(g_base + g_found.ship->getter)(player) != nullptr;
}

Walking WalkingUp() {
    Walking w;
    if (!g_found.walking) {
        w.why = "discovery found no walking up";
        return w;
    }
    const std::optional<bool> ship = InShip();
    if (!ship) {
        w.why = "the player does not read";
        return w;
    }
    // Asked before the character's state, which still reads as walking for a
    // moment after the explorer takes the cockpit (no-mans-sky-headtracking's
    // notes "automatic gravity-relative yaw").
    if (*ship) {
        w.why = "in a ship";
        return w;
    }
    const ::uht::nms::Walking& f = *g_found.walking;
    const std::uintptr_t player = Globals() + g_found.ship->player;
    const std::optional<std::uint64_t> holder = Read<std::uint64_t>(player + f.holder);
    const std::optional<std::uint64_t> character = holder && *holder ? Read<std::uint64_t>(static_cast<std::uintptr_t>(*holder) + f.character) : std::nullopt;
    const std::optional<std::int32_t> s = character && *character ? Read<std::int32_t>(static_cast<std::uintptr_t>(*character) + f.state) : std::nullopt;
    if (!s) {
        w.why = "the character's state does not read";
        return w;
    }
    if (std::find(f.noHorizon.begin(), f.noHorizon.end(), *s) != f.noHorizon.end()) {
        w.why = "dead, in a full-body animation or on a spacewalk";
        return w;
    }
    const std::optional<std::array<float, 3>> up = Read<std::array<float, 3>>(player + f.bodyUp);
    if (!up) {
        w.why = "the body's up does not read";
        return w;
    }
    const double lengthSquared = double((*up)[0]) * (*up)[0] + double((*up)[1]) * (*up)[1] + double((*up)[2]) * (*up)[2];
    if (!(lengthSquared >= kMinUpSquared && lengthSquared <= kMaxUpSquared)) {
        w.why = "the body's up is not a direction";
        return w;
    }
    const double inverse = 1.0 / std::sqrt(lengthSquared);
    for (int i = 0; i < 3; ++i) w.up[i] = static_cast<float>((*up)[i] * inverse);
    w.have = true;
    w.why = "on foot";
    return w;
}

std::optional<double> Aspect() {
    const std::optional<std::uint64_t> gfx = Read<std::uint64_t>(g_base + g_found.graphics);
    if (!gfx || !*gfx) return std::nullopt;
    const std::optional<std::int32_t> w = Read<std::int32_t>(static_cast<std::uintptr_t>(*gfx) + g_found.renderSize->width);
    const std::optional<std::int32_t> h = Read<std::int32_t>(static_cast<std::uintptr_t>(*gfx) + g_found.renderSize->height);
    if (!w || !h || *w < kMinWidth || *h < kMinHeight || *w > kMaxSide || *h > kMaxSide) return std::nullopt;
    return static_cast<double>(*w) / *h;
}

std::string Describe() { return g_described; }

}  // namespace uht::nms::state
