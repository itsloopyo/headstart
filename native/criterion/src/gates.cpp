// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "gates.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "gate_recipes.h"

namespace uht::criterion::gates {
namespace {

namespace log = ::cameraunlock::logging;
namespace mem = ::cameraunlock::memory;

struct Value {
    const profile::GateValue* spec;
    std::uintptr_t address;
    // The vtable of the class the value's object must be of; 0 for flags.
    std::uint32_t vtable;
    std::uint32_t last;
    // The first four bytes of the object last named; 0 for flags.
    std::uint32_t lastFirst;
    bool read;
};

std::vector<profile::GateValue> g_specs;
std::vector<Value> g_values;
std::string g_heldBy;
// Why each value that holds the pose off and was not found holds it.
std::vector<std::string> g_unfound;

// Where the value `spec` names lies, found by its recipe.
std::uintptr_t Locate(const profile::GateValue& spec, const std::vector<scan::Run>& runs) {
    try {
        switch (spec.recipe) {
            case profile::GateValue::Recipe::kPushedStringStore:
                return gate_recipes::PushedStringStore(runs, spec.text, spec.store, spec.window);
            case profile::GateValue::Recipe::kFlagWord:
                return gate_recipes::SetAndClearedBits(runs, spec.mask).address;
            case profile::GateValue::Recipe::kFunctionStore:
                return gate_recipes::FunctionStore(runs, spec.text);
        }
    } catch (const std::runtime_error& e) {
        throw std::runtime_error("gate value '" + spec.name + "' (" + spec.why + ") was not found: " + e.what());
    }
    throw std::logic_error("gate value '" + spec.name + "' has a recipe the backend does not run");
}

// The class the object a value names must be of to hold.
gate_recipes::MadeClass ClassOf(const profile::GateValue& spec, const std::vector<scan::Run>& runs) {
    try {
        return gate_recipes::MostMadeClass(runs, spec.objectMadeBy);
    } catch (const std::runtime_error& e) {
        throw std::runtime_error("gate value '" + spec.name + "' (" + spec.why + "): the class its object is matched against was not found: " +
                                 e.what());
    }
}

// A value that holds the pose off and was not found holds it for good: what it
// stands for (a menu, a pause) cannot be told from play without it.
void NotFound(const profile::GateValue& spec, const std::string& why) {
    if (!spec.gates) {
        log::Line("gates: %s, logged only, is not read: %s", spec.name.c_str(), why.c_str());
        return;
    }
    log::Line("gates: %s holds the pose off throughout, since it was not found: %s", spec.name.c_str(), why.c_str());
    g_unfound.push_back(spec.name + " was not found, so " + spec.why + " cannot be told from play");
}

}  // namespace

void Install(const profile::Profile& profile, const std::vector<scan::Run>& runs) {
    g_specs = profile.gateValues;
    for (const profile::GateValue& spec : g_specs) {
        std::uintptr_t address = 0;
        std::uint32_t vtable = 0;
        try {
            address = Locate(spec, runs);
            if (!spec.objectMadeBy.empty()) {
                const gate_recipes::MadeClass made = ClassOf(spec, runs);
                vtable = made.vtable;
                log::Line("gates: %s class: %s", spec.name.c_str(), made.counted.c_str());
            }
        } catch (const std::runtime_error& e) {
            NotFound(spec, e.what());
            continue;
        }
        std::uint32_t now = 0;
        if (!mem::SafeRead(address, now)) {
            NotFound(spec, "it was found at " + scan::Hex(address) + ", which cannot be read");
            continue;
        }
        g_values.push_back({&spec, address, vtable, now, 0, true});
        if (vtable)
            log::Line("gates: %s at 0x%08X (now 0x%X), %s while the object it names has vtable 0x%08X: %s", spec.name.c_str(),
                      static_cast<unsigned>(address), now, spec.gates ? "holds the pose off" : "logged only", vtable, spec.why.c_str());
        else
            log::Line("gates: %s at 0x%08X (now 0x%X), %s: %s", spec.name.c_str(), static_cast<unsigned>(address), now,
                      spec.gates ? "holds the pose off while it is set" : "logged only", spec.why.c_str());
    }
}

bool AnyHolds() {
    return !g_unfound.empty() || std::any_of(g_values.begin(), g_values.end(), [](const Value& v) { return v.spec->gates; });
}

std::string Unfound() { return g_unfound.empty() ? std::string() : g_unfound.front(); }

std::string HeldBy() {
    std::string held = g_unfound.empty() ? std::string() : g_unfound.front();
    for (Value& v : g_values) {
        std::uint32_t now = 0, first = 0;
        const bool valueRead = mem::SafeRead(v.address, now);
        const bool read = valueRead && (!v.vtable || now == 0 || mem::SafeRead(static_cast<std::uintptr_t>(now), first));
        if (!read) {
            if (v.read) {
                if (!valueRead) log::Line("gates: %s at 0x%08X cannot be read", v.spec->name.c_str(), static_cast<unsigned>(v.address));
                else log::Line("gates: %s names an object at 0x%X that cannot be read", v.spec->name.c_str(), now);
            }
            v.read = false;
            if (v.spec->gates && held.empty()) held = v.spec->name + " cannot be read";
            continue;
        }
        v.read = true;
#ifdef UHT_DEV_INPUT
        if (now != v.last || first != v.lastFirst)
            log::Line("gates: dev %s 0x%X (first 0x%X) -> 0x%X (first 0x%X)", v.spec->name.c_str(), v.last, v.lastFirst, now, first);
#endif
        v.last = now;
        v.lastFirst = first;
        const bool set = v.vtable ? now != 0 && first == v.vtable : (now & v.spec->mask) != 0;
        if (v.spec->gates && set && held.empty()) held = v.spec->why;
    }
    if (held != g_heldBy) {
        log::Line(held.empty() ? "gates: nothing holds the pose now" : "gates: the pose is held: %s", held.c_str());
        g_heldBy = held;
    }
    return held;
}

}  // namespace uht::criterion::gates
