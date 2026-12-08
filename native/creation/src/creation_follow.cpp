// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_follow.h"

#include <Windows.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "creation_player.h"
#include "creation_view.h"
#include <cameraunlock/memory/process_memory.h>
#include "live_light.h"

namespace uht::creation::follow {
namespace {

namespace log = cameraunlock::logging;

constexpr std::uint16_t kMaxChildren = 256;
// How far into PlayerCharacter a node a path starts from is looked for, and how
// often it is looked for again while it is not found (the player's 3D loads
// after the save does).
constexpr std::uint64_t kMemberScanBytes = 0x2000;
constexpr ULONGLONG kScanEveryMs = 2000;
// An anchor whose path stops resolving for this long is looked for again (a
// skeleton rebuilt on a load or an outfit change may sit in another member);
// a search that finds nothing for this long is logged once.
constexpr ULONGLONG kLostAfterMs = 5000;
constexpr ULONGLONG kNotFoundLogMs = 60000;

struct Followed {
    std::vector<std::string> nodes;
    std::uint64_t anchorAt = 0;  // PlayerCharacter -> the first node, or to the BSLight for a light
    ULONGLONG scannedAt = 0;     // when the members were last read for the first node
    ULONGLONG searchSince = 0;   // when the search for the first node began, 0 while one is held
    bool loggedNotFound = false;
    ULONGLONG lostSince = 0;     // when the held anchor stopped resolving, 0 while it resolves
    std::string candidatesLogged;  // what the last scan that found several logged
    bool light = false;
    double multiplier = 0;
    std::string label;

    std::uintptr_t node = 0;  // the node last found, and its parent
    std::uintptr_t parent = 0;
    Transform own{};
    std::uint8_t written[0x40] = {};
    bool haveWritten = false;
    bool loggedFound = false;
    std::uintptr_t lightChecked = 0;  // the NiLight whose classes were last read, and whether they were lights
    bool lightClasses = false;
    int spotLogged = -1;
    ULONGLONG spotLoggedAt = 0;
    bool reported = false;  // its first turn is said once
};

const cameraunlock::memory::ProcessMemory g_mem;
cameraunlock::memory::ModuleMap g_map;
Layout g_layout;
Orientation g_orientation = Orientation::AxesInColumns;
std::vector<Followed> g_follows;

std::string NameOf(std::uintptr_t node) {
    const std::uintptr_t entry = g_mem.Ptr(node + g_layout.nodeName);
    if (!cameraunlock::memory::PlausiblePtr(entry)) return {};
    return g_mem.Ascii(entry + g_layout.nameText, 128);
}

bool NameIs(std::uintptr_t node, const std::string& name) {
    const std::uintptr_t entry = g_mem.Ptr(node + g_layout.nodeName);
    return cameraunlock::memory::PlausiblePtr(entry) ? AsciiIs(g_mem, entry + g_layout.nameText, name) : name.empty();
}

std::uintptr_t ChildNamed(std::uintptr_t parent, const std::string& name) {
    const std::uintptr_t children = g_mem.Ptr(parent + g_layout.children);
    const std::uint16_t count = g_mem.Or0<std::uint16_t>(parent + g_layout.childCount);
    if (!cameraunlock::memory::PlausiblePtr(children) || count > kMaxChildren) return 0;
    std::uintptr_t match = 0;
    for (std::uint16_t i = 0; i < count; ++i) {
        const std::uintptr_t child = g_mem.Ptr(children + i * g_layout.childStride);
        if (!cameraunlock::memory::PlausiblePtr(child) || g_mem.Ptr(child + g_layout.parent) != parent || !NameIs(child, name)) continue;
        // Two children of one name: which one the profile means cannot be told.
        if (match) return 0;
        match = child;
    }
    return match;
}

// The end of `f`'s path from `first`, a node named its first name, each later
// name a child of the one before; 0 where the path breaks.
std::uintptr_t Resolve(const Followed& f, std::uintptr_t first, std::uintptr_t* parentOut = nullptr) {
    std::uintptr_t at = first, parent = 0;
    for (std::size_t i = 1; i < f.nodes.size() && at; ++i) {
        parent = at;
        at = ChildNamed(at, f.nodes[i]);
    }
    if (parentOut) *parentOut = parent;
    return at;
}

// The PlayerCharacter member that holds the one node named `name` from which
// the whole path resolves, 0 while no member does. Several members may hold
// that one node; two such nodes (a first-person and a third-person skeleton)
// cannot be told apart, so they are logged and none is taken.
std::uint64_t MemberHolding(Followed& f, std::uintptr_t player, const std::string& name) {
    std::vector<std::pair<std::uintptr_t, std::uint64_t>> nodes;  // node, first member holding it
    for (std::uint64_t at = 0; at < kMemberScanBytes; at += 8) {
        const std::uintptr_t p = g_mem.Ptr(player + at);
        if (!cameraunlock::memory::PlausiblePtr(p) || !NameIs(p, name)) continue;
        if (ClassOf(g_mem, g_map, p).find("Node") == std::string::npos || !Resolve(f, p)) continue;
        bool seen = false;
        for (const auto& [node, first] : nodes) seen = seen || node == p;
        if (!seen) nodes.emplace_back(p, at);
    }
    if (nodes.size() == 1) {
        f.candidatesLogged.clear();
        return nodes.front().second;
    }
    if (nodes.size() > 1) {
        std::string list;
        for (const auto& [node, first] : nodes) {
            char item[200];
            std::snprintf(item, sizeof(item), "%s+0x%llx (%s under '%s')", list.empty() ? "" : ", ",
                          static_cast<unsigned long long>(first), ClassOf(g_mem, g_map, node).c_str(),
                          NameOf(g_mem.Ptr(node + g_layout.parent)).c_str());
            list += item;
        }
        if (list != f.candidatesLogged) {
            f.candidatesLogged = list;
            log::Line("follow: %zu nodes named %s hang off PlayerCharacter, at %s, so %s is not followed until one is left",
                      nodes.size(), name.c_str(), list.c_str(), f.label.c_str());
        }
    }
    return 0;
}

// The followed node as it stands this frame, 0 when there is none. One found
// before is trusted only while it still hangs off the same anchor chain under
// its own name, since a reloaded skeleton frees it.
std::uintptr_t Find(Followed& f, std::uintptr_t player) {
    const ULONGLONG now = GetTickCount64();
    if (!f.anchorAt) {
        if (!f.searchSince) f.searchSince = now;
        if (f.scannedAt && now - f.scannedAt < kScanEveryMs) return 0;
        f.scannedAt = now;
        f.anchorAt = MemberHolding(f, player, f.nodes.front());
        if (!f.anchorAt) {
            if (!f.loggedNotFound && now - f.searchSince >= kNotFoundLogMs) {
                f.loggedNotFound = true;
                log::Line("follow: %s not found: after %llu s no PlayerCharacter member in its first 0x%llx bytes holds a node "
                          "named %s that the path resolves from; still looking",
                          f.label.c_str(), static_cast<unsigned long long>((now - f.searchSince) / 1000),
                          static_cast<unsigned long long>(kMemberScanBytes), f.nodes.front().c_str());
            }
            return 0;
        }
        f.searchSince = 0;
        f.lostSince = 0;
        log::Line("follow: %s starts at PlayerCharacter +0x%llx, the one member holding a node named %s", f.label.c_str(),
                  static_cast<unsigned long long>(f.anchorAt), f.nodes.front().c_str());
    }
    const std::uintptr_t first = g_mem.Ptr(player + f.anchorAt);
    std::uintptr_t parent = 0;
    std::uintptr_t at = cameraunlock::memory::PlausiblePtr(first) && NameIs(first, f.nodes.front()) ? Resolve(f, first, &parent) : 0;
    if (!at) {
        if (!f.lostSince) f.lostSince = now;
        if (now - f.lostSince >= kLostAfterMs) {
            log::Line("follow: %s no longer resolves from PlayerCharacter +0x%llx, looked for again", f.label.c_str(),
                      static_cast<unsigned long long>(f.anchorAt));
            f.anchorAt = 0;
            f.lostSince = 0;
            f.scannedAt = 0;
        }
        parent = 0;
    } else {
        f.lostSince = 0;
    }
    if (at != f.node) {
        f.node = at;
        f.parent = parent;
        f.haveWritten = false;
        if (at && !f.loggedFound) {
            f.loggedFound = true;
            log::Line("follow: %s found, it turns with the head at x%.2f", f.label.c_str(), f.multiplier);
        }
    }
    return at;
}

void Report(Followed& f, const Transform& clean, const Transform& view, const Transform& cleanWorld,
            const Transform& world) {
    const double viewTurn = TurnBetween(clean.rot, view.rot);
    if (viewTurn < 5.0 || f.reported) return;
    f.reported = true;
    log::Line("follow: turned %s %.1f deg off the game's, the view %.1f deg (x%.2f)", f.label.c_str(),
              TurnBetween(cleanWorld.rot, world.rot), viewTurn, TurnBetween(cleanWorld.rot, world.rot) / viewTurn);
}

// The NiLight of the light the player carries while it is a spot, 0 otherwise.
// Fallout 4 keeps the Pip-Boy light and a power armor helmet's lamp in one
// member; the lamp is a spot, the Pip-Boy light an omni, and only the lamp
// turns with the head. A spot is told by its BSLight's light type, and its
// cone has to read as one too.
std::uintptr_t FindLight(Followed& f, std::uintptr_t player) {
    const std::uintptr_t bsLight = g_mem.Ptr(player + f.anchorAt);
    const std::uintptr_t niLight = cameraunlock::memory::PlausiblePtr(bsLight) ? g_mem.Ptr(bsLight + g_layout.lightObject) : 0;
    if (!cameraunlock::memory::PlausiblePtr(niLight)) return 0;
    if (niLight != f.lightChecked) {
        f.lightChecked = niLight;
        const std::string bsClass = ClassOf(g_mem, g_map, bsLight);
        const std::string niClass = ClassOf(g_mem, g_map, niLight);
        f.lightClasses = LightClass(bsClass) && (niClass == "NiPointLight" || niClass == "NiSpotLight");
        f.spotLogged = -1;
        if (!f.lightClasses)
            log::Line("follow: the player's light reads as %s holding %s, not a BSLight holding an NiLight, so it is left alone",
                      bsClass.empty() ? "nothing" : bsClass.c_str(), niClass.empty() ? "nothing" : niClass.c_str());
        else
            log::Line("follow: the player's light is a %s holding an %s", bsClass.c_str(), niClass.c_str());
    }
    if (!f.lightClasses) return 0;
    const std::uint32_t type = g_mem.Or0<std::uint32_t>(bsLight + g_layout.lightType);
    const std::uint32_t bits = g_mem.Or0<std::uint32_t>(bsLight + g_layout.lightCone);
    float cosine;
    std::memcpy(&cosine, &bits, sizeof(cosine));
    const bool spot = type == g_layout.spotLightType && SpotCone(cosine);
    const ULONGLONG now = GetTickCount64();
    if (f.spotLogged != static_cast<int>(spot) && now - f.spotLoggedAt >= 5000) {
        f.spotLogged = spot;
        f.spotLoggedAt = now;
        log::Line("follow: the player's light is %s (light type %u, cone 0x%08X)",
                  spot ? "a spot, it turns with the head" : "not a spot, it stays", type, bits);
    }
    return spot ? niLight : 0;
}

// The light hangs from no node the player owns: the game sets its world, and
// that world is turned about the eye. A light that stops being a spot gets the
// game's world back if nothing has written it since; one that is replaced is
// left alone, since the game may have freed it.
void CarryLight(Followed& f, std::uintptr_t player, const Transform& clean, const Transform& view) {
    const Storage s = g_layout.storage;
    const std::size_t n = g_layout.transformSize;
    const std::uintptr_t light = FindLight(f, player);
    std::uint8_t raw[0x40];
    if (light != f.node) {
        if (f.node && f.haveWritten && f.node == f.lightChecked && g_mem.Read(f.node + g_layout.world, raw, n) &&
            std::memcmp(raw, f.written, n) == 0)
            view::WriteTransform(f.node + g_layout.world, f.own, s);
        f.node = light;
        f.haveWritten = false;
    }
    if (!light) return;
    Transform world{};
    if (!ReadTransform(g_mem, light + g_layout.world, s, world) || !g_mem.Read(light + g_layout.world, raw, n)) return;
    if (!f.haveWritten || std::memcmp(raw, f.written, n) != 0) f.own = world;
    Transform next = CarriedWorld(f.own, clean, view, g_orientation, uht::view::LightMultiplier());
    next.scale = f.own.scale;
    if (!view::WriteTransform(light + g_layout.world, next, s) || !g_mem.Read(light + g_layout.world, f.written, n)) {
        f.haveWritten = false;
        return;
    }
    f.haveWritten = true;
    Report(f, clean, view, f.own, next);
}

}  // namespace

void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const Discovery& d, std::uint64_t playerLight,
             const std::vector<uht::profile::BasicFollow<profile::Path>>& follows, double multiplier) {
    g_layout = d.layout;
    g_orientation = d.orientation;
    if (!g_layout.nodeName)
        throw std::runtime_error("[[follow]] finds its nodes by name, and where a node keeps its name or its characters was not read off this build's code");
    g_map = map;
    for (const auto& cfg : follows) {
        Followed f;
        f.multiplier = multiplier;
        if (cfg.component.root == "spot_light") {
            f.light = true;
            f.label = "the player's spot light";
            f.anchorAt = playerLight;
            if (!f.anchorAt) continue;
            if (!g_layout.lightObject || !g_layout.lightType || !g_layout.spotLightType || !g_layout.lightCone)
                throw std::runtime_error("[[follow]] spot_light reads BSLight, whose layout was not read off this build's code");
            g_follows.push_back(std::move(f));
            continue;
        }
        f.nodes = cfg.component.nodes;
        for (std::size_t i = 0; i < f.nodes.size(); ++i) f.label += (i ? "." : "") + f.nodes[i];
        g_follows.push_back(std::move(f));
    }
    if (g_follows.empty()) return;
    player::Find(mem, map);
    for (const Followed& f : g_follows)
        if (f.light)
            log::Line("follow: %s, from PlayerCharacter +0x%llx, x%.2f", f.label.c_str(), static_cast<unsigned long long>(f.anchorAt),
                      f.multiplier);
        else
            log::Line("follow: %s, from the PlayerCharacter member found holding %s once the player has 3D, x%.2f",
                      f.label.c_str(), f.nodes.front().c_str(), f.multiplier);
}

void Carry(const Transform& clean, const Transform& view) {
    if (g_follows.empty()) return;
    const std::uintptr_t player = player::Current();
    if (!player) return;
    const Storage s = g_layout.storage;
    const std::size_t n = g_layout.transformSize;
    for (Followed& f : g_follows) {
        if (f.light) {
            CarryLight(f, player, clean, view);
            continue;
        }
        const std::uintptr_t node = Find(f, player);
        if (!node) continue;
        Transform parentWorld{}, local{};
        std::uint8_t raw[0x40];
        if (!ReadTransform(g_mem, f.parent + g_layout.world, s, parentWorld) ||
            !ReadTransform(g_mem, node + g_layout.local, s, local) || !g_mem.Read(node + g_layout.local, raw, n))
            continue;
        if (!f.haveWritten || std::memcmp(raw, f.written, n) != 0) f.own = local;
        const Transform cleanWorld = Compose(parentWorld, f.own, g_orientation);
        const Transform world = CarriedWorld(cleanWorld, clean, view, g_orientation, uht::view::LightMultiplier());
        Transform next = LocalFor(parentWorld, world, g_orientation);
        next.scale = f.own.scale;
        if (!view::WriteTransform(node + g_layout.local, next, s) || !g_mem.Read(node + g_layout.local, f.written, n)) {
            f.haveWritten = false;
            continue;
        }
        f.haveWritten = true;
        Report(f, clean, view, cleanWorld, world);
    }
}

}  // namespace uht::creation::follow
