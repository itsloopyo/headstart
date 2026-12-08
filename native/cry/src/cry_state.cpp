// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_state.h"

#include <map>
#include <optional>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/memory/process_memory.h>

namespace uht::crystate {
namespace {

namespace log = ::cameraunlock::logging;
using Gate = cry::profile::Gate;

const cameraunlock::memory::ProcessMemory g_mem;
std::uintptr_t g_base = 0;
std::vector<cameraunlock::memory::ModuleMap> g_code;
std::map<std::string, cry::value::Chain> g_values;
std::uintptr_t g_multiplayer = 0;
std::optional<cry::EnvField> g_multiplayerEnv;

// A value looked up by name once, at Install, not each frame: the chain
// discovery found, null for gEnv->bMultiplayer, or &g_lost for a value
// discovery did not find, which never reads.
using Source = const cry::value::Chain*;
const cry::value::Chain g_lost{};

struct LiveGate {
    Gate gate;
    Source path = nullptr;
    std::vector<Source> unless, unlessAny;
    // The reason given while the value does not read.
    std::string unreadReason;
};
std::vector<LiveGate> g_gates;
std::vector<Source> g_aiming;

using Lost = std::map<std::string, std::string>;

Source SourceOf(const std::string& name, const Lost& missing) {
    if (name == "multiplayer") return nullptr;
    return missing.count(name) ? &g_lost : &g_values.at(name);
}

std::vector<Source> SourcesOf(const std::vector<std::string>& names, const Lost& missing) {
    std::vector<Source> out;
    for (const std::string& name : names) out.push_back(SourceOf(name, missing));
    return out;
}

std::optional<double> Value(Source source) {
    if (source == &g_lost) return std::nullopt;
    if (!source) {
        std::uint8_t flag = 0;
        std::uintptr_t at = g_multiplayer;
        if (!at && g_multiplayerEnv) {
            const std::uintptr_t env = g_mem.Ptr(g_multiplayerEnv->global);
            if (!cameraunlock::memory::PlausiblePtr(env)) return std::nullopt;
            at = env + g_multiplayerEnv->offset;
        }
        if (!at || !g_mem.Read(at, &flag, 1)) return std::nullopt;
        return flag;
    }
    return cry::value::Read(g_mem, g_base, g_code, *source);
}

bool Truthy(Source source) {
    const auto v = Value(source);
    return v && *v != 0;
}

}  // namespace

void Install(std::uintptr_t moduleBase, const cameraunlock::memory::ModuleMap& module, const cry::profile::Profile& profile,
             const std::map<std::string, cry::value::Chain>& values, const std::map<std::string, std::string>& missing,
             std::uintptr_t multiplayer, const std::optional<cry::EnvField>& multiplayerEnv,
             const std::vector<cameraunlock::memory::ModuleMap>& otherCode) {
    g_base = moduleBase;
    g_code = {module};
    g_code.insert(g_code.end(), otherCode.begin(), otherCode.end());
    g_multiplayer = multiplayer;
    g_multiplayerEnv = multiplayerEnv;
    g_values = values;
    for (const Gate& g : profile.gates) {
        const auto lost = missing.find(g.path);
        g_gates.push_back({g, SourceOf(g.path, missing), SourcesOf(g.unless, missing), SourcesOf(g.unlessAny, missing),
                           lost == missing.end() ? g.reason + " (" + g.path + " does not read)"
                                                 : g.reason + " (discovery did not find " + g.path + ": " + lost->second + ")"});
        for (const std::string& name : cry::profile::Reads(g)) {
            const auto why = missing.find(name);
            if (why == missing.end()) continue;
            log::Line(name != g.path ? "gates: '%s' never stands aside for the value %s, which discovery did not find (%s)"
                      : g.unreadable == Gate::Unreadable::Pass
                          ? "gates: '%s' lets the pose through, being unreadable = \"pass\": discovery did not find the value %s (%s)"
                          : "gates: '%s' holds the pose off: discovery did not find the value %s (%s)",
                      g.reason.c_str(), name.c_str(), why->second.c_str());
        }
    }
    if (profile.ads) {
        bool found = true;
        for (const std::string& name : profile.ads->aiming)
            if (missing.count(name)) {
                log::Line("ads: [ads] stands aside, as discovery did not find the value %s (%s)", name.c_str(),
                          missing.at(name).c_str());
                found = false;
                break;
            }
        if (found) g_aiming = SourcesOf(profile.ads->aiming, missing);
    }
    for (const LiveGate& l : g_gates) log::Line("gates: %s (value %s)", l.gate.reason.c_str(), l.gate.path.c_str());
}

bool AdsReady() { return !g_aiming.empty(); }

std::string HeldBy() {
    for (const LiveGate& l : g_gates) {
        const Gate& g = l.gate;
        bool aside = !l.unless.empty();
        for (const Source u : l.unless) aside = aside && Truthy(u);
        for (const Source u : l.unlessAny) aside = aside || Truthy(u);
        if (aside) continue;
        const std::optional<double> v = Value(l.path);
        if (!v) {
            if (g.unreadable == Gate::Unreadable::Pass) continue;
            return l.unreadReason;
        }
        if (cry::profile::HoldsAt(g, *v) && !::uht::profile::CutsceneLifted(g)) return g.reason;
    }
    return {};
}

bool Aiming() {
    for (const Source a : g_aiming)
        if (Truthy(a)) return true;
    return false;
}

}  // namespace uht::crystate
