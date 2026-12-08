// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "shapes.h"

#include <stdexcept>

#include "discovery.h"

namespace uht::source {

std::optional<TraceLayout> TraceLayoutOf(const ArgumentReads& reads, std::string& why) {
    const auto bytes = reads.bytes.find(kTraceRayTrace);
    if (bytes == reads.bytes.end() || bytes->second.empty()) {
        why = "TraceRay reads no byte of its trace_t, so where startsolid is cannot be told";
        return std::nullopt;
    }
    const std::int32_t startSolid = *bytes->second.rbegin();
    const auto floats = reads.floats.find(kTraceRayTrace);
    std::optional<std::int32_t> fraction;
    if (floats != reads.floats.end())
        for (const std::int32_t d : floats->second)
            if (d >= 0 && d < startSolid) fraction = d;
    if (!fraction || startSolid <= 0) {
        why = "TraceRay touches no float of its trace_t below the byte it reads at +" + std::to_string(startSolid) +
              ", so where fraction is cannot be told";
        return std::nullopt;
    }
    if (*fraction % 4 != 0 || startSolid != *fraction + kFractionToStartSolid) {
        why = "TraceRay's trace_t reads put fraction at +" + std::to_string(*fraction) + " and startsolid at +" +
              std::to_string(startSolid) + ", which are not an aligned float and the byte " +
              std::to_string(kFractionToStartSolid) + " past it";
        return std::nullopt;
    }
    return TraceLayout{static_cast<std::uint32_t>(*fraction), static_cast<std::uint32_t>(startSolid)};
}


std::optional<TraceLayout> FindTraceLayout(const Image& engine, Va traceRay, const std::vector<Va>& methods, std::string& why) {
    ArgumentReads reads;
    try {
        reads = ReadArguments(engine, traceRay, 4, methods);
    } catch (const std::runtime_error& e) {
        why = "TraceRay at " + Hex(traceRay) + " cannot be read: " + e.what();
        return std::nullopt;
    }
    std::optional<TraceLayout> layout = TraceLayoutOf(reads, why);
    if (!layout) why = "TraceRay at " + Hex(traceRay) + ": " + why;
    return layout;
}

EngineClientGetters PickEngineClientGetters(const std::vector<Va>& methods, const std::vector<int>& localPlayer,
                                            const std::map<EngineGetter::Source, std::vector<int>>& plain,
                                            const std::set<EngineGetter::Source>& compared, std::string& why) {
    std::set<Va> maxClients;
    for (const auto& [source, slots] : plain)
        if (compared.count(source))
            for (const int s : slots) maxClients.insert(methods[static_cast<std::size_t>(s)]);
    std::set<Va> local;
    for (const int s : localPlayer) local.insert(methods[static_cast<std::size_t>(s)]);
    if (local.size() != 1)
        why = std::to_string(local.size()) +
              " methods load a global or a field of what a call returns and return one more (GetLocalPlayer), not one";
    else if (maxClients.size() != 1)
        why = std::to_string(maxClients.size()) +
              " methods return a global or a field of what a call returns that another method compares a register with "
              "(GetMaxClients), not one";
    else
        return {*maxClients.begin(), *local.begin()};
    return {};
}

EntityListMethods PickEntityListMethods(const std::vector<ListMethodShape>& shapes, std::string& why) {
    const auto plain = [&](std::size_t i) { return shapes[i].oneArgument && !shapes[i].directCalls; };
    std::vector<int> handles;
    std::set<std::int32_t> unknownCalls;
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        const ListMethodShape& s = shapes[i];
        if (plain(i) && s.ownCalls.size() == 1 && s.otherCalls.size() == 1) {
            handles.push_back(static_cast<int>(i));
            unknownCalls.insert(*s.ownCalls.begin());
        }
    }
    if (handles.size() != 2 || unknownCalls.size() != 1) {
        why = std::to_string(handles.size()) + " methods taking one argument call a virtual of `this` and one of something else, "
              "through " + std::to_string(unknownCalls.size()) + " slots of `this`, not two through one (the FromHandle lookups)";
        return {};
    }
    const std::int32_t unknownCall = *unknownCalls.begin();
    const std::size_t unknown = static_cast<std::size_t>(unknownCall) / sizeof(Va);
    const auto callsNothing = [&](std::size_t i) { return shapes[i].ownCalls.empty() && shapes[i].otherCalls.empty(); };
    if (unknownCall < 0 || unknownCall % static_cast<std::int32_t>(sizeof(Va)) != 0 || unknown >= shapes.size() || !plain(unknown) || !callsNothing(unknown)) {
        why = "the FromHandle lookups call `this` at +" + std::to_string(unknownCall) +
              ", which is not a method taking one argument that makes no call (GetClientUnknownFromHandle)";
        return {};
    }
    const std::int32_t k0 = *shapes[static_cast<std::size_t>(handles[0])].otherCalls.begin();
    const std::int32_t k1 = *shapes[static_cast<std::size_t>(handles[1])].otherCalls.begin();
    if (k0 == k1) {
        why = "both FromHandle lookups make the same call (+" + std::to_string(k0) + ") on what they look up";
        return {};
    }
    std::vector<int> entity, networkable;
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        if (i == unknown || !plain(i) || !shapes[i].ownCalls.empty()) continue;
        const std::set<std::int32_t>& other = shapes[i].otherCalls;
        if (other.size() == 1 && (other.count(k0) || other.count(k1))) entity.push_back(static_cast<int>(i));
        else if (other.empty() && shapes[i].loadsIndexed) networkable.push_back(static_cast<int>(i));
    }
    if (entity.size() != 1 || networkable.size() != 1) {
        why = std::to_string(entity.size()) + " methods taking one argument make one call, not on `this`, that a FromHandle lookup "
              "makes too (GetClientEntity), and " + std::to_string(networkable.size()) +
              " make no call and load by index from `this` (GetClientNetworkable), not one each";
        return {};
    }
    EntityListMethods out;
    out.unknownFromHandle = static_cast<int>(unknown);
    out.entity = entity[0];
    out.networkable = networkable[0];
    const std::int32_t entityCall = *shapes[static_cast<std::size_t>(entity[0])].otherCalls.begin();
    out.entityFromHandle = entityCall == k0 ? handles[0] : handles[1];
    out.networkableFromHandle = entityCall == k0 ? handles[1] : handles[0];
    return out;
}

}  // namespace uht::source
