// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ue_engine.h"

namespace uht::ue {

// Everything the view hook needs, found in a running game with no per-build data.
struct Discovery {
    cu::Objects objects;
    cu::ReflectionLayout layout;
    std::uintptr_t processEvent = 0;
    std::size_t viewPointSlot = 0;
    std::unordered_set<std::uintptr_t> viewPointTargets;
    // The functions whose GetPlayerViewPoint call is the render view: every
    // LocalPlayer virtual, and every function that makes a view call through the
    // slot. A call from anywhere else is gameplay.
    std::unordered_set<std::uintptr_t> renderFunctions;
    std::size_t localPlayerVirtuals = 0, viewCallers = 0;
    ViewInfoLayout viewInfo;
};

enum class DiscoveryStage { Names, Objects, Header, Types, Reflection, ProcessEvent, ViewInfo, LocalPlayer, ViewPoint, Done };

struct DiscoveryResult {
    std::optional<Discovery> found;
    DiscoveryStage reached = DiscoveryStage::Names;
    std::string why;
    // The stage failed on an object the engine has not created yet, so asking
    // again once it has started further may succeed.
    bool notLoaded = false;
    // The objects, once the array and names were found, for diagnostics after a later stage fails.
    std::optional<cu::Objects> partial;
    // Milliseconds each completed stage took, in order.
    std::vector<std::pair<DiscoveryStage, long long>> timings;
};

const char* StageName(DiscoveryStage stage);

// Runs every probe in order and stops at the first that fails. A failure before
// Types usually means the engine has not finished starting, and is worth asking
// again; one after it is a fact about this build. `stageDone` hears each stage
// as it completes, with the milliseconds it took.
DiscoveryResult Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
                         const std::function<void(DiscoveryStage, long long)>& stageDone = {});

// One line per value, offsets as RVAs from the module base.
std::vector<std::string> Describe(const Discovery& d, const cameraunlock::memory::ModuleMap& module);

}  // namespace uht::ue
