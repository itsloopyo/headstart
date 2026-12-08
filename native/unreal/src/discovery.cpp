// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <chrono>
#include <cstdio>

#include <cameraunlock/unreal/ue_discovery.h>

namespace uht::ue {
namespace {

std::string Hex(std::uint64_t v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

}  // namespace

// Core's reflection stages come first in DiscoveryStage, in core's order.
static_assert(static_cast<int>(DiscoveryStage::Names) == static_cast<int>(cu::ReflectionStage::Names));
static_assert(static_cast<int>(DiscoveryStage::Objects) == static_cast<int>(cu::ReflectionStage::Objects));
static_assert(static_cast<int>(DiscoveryStage::Header) == static_cast<int>(cu::ReflectionStage::Header));
static_assert(static_cast<int>(DiscoveryStage::Types) == static_cast<int>(cu::ReflectionStage::Types));
static_assert(static_cast<int>(DiscoveryStage::Reflection) == static_cast<int>(cu::ReflectionStage::Reflection));
static_assert(static_cast<int>(DiscoveryStage::ProcessEvent) == static_cast<int>(cu::ReflectionStage::ProcessEvent));

const char* StageName(DiscoveryStage stage) {
    switch (stage) {
        case DiscoveryStage::ViewPoint: return "GetPlayerViewPoint";
        case DiscoveryStage::LocalPlayer: return "LocalPlayer functions";
        case DiscoveryStage::ViewInfo: return "MinimalViewInfo";
        case DiscoveryStage::Done: return "done";
        default: return cu::StageName(static_cast<cu::ReflectionStage>(stage));
    }
}

DiscoveryResult Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
                         const std::function<void(DiscoveryStage, long long)>& stageDone) {
    DiscoveryResult r;
    cu::ReflectionDiscoveryResult found = cu::DiscoverReflection(mem, module, code, [&](cu::ReflectionStage stage, long long ms) {
        r.timings.emplace_back(static_cast<DiscoveryStage>(stage), ms);
        if (stageDone) stageDone(static_cast<DiscoveryStage>(stage), ms);
    });
    r.notLoaded = found.notLoaded;
    r.partial = std::move(found.partial);
    if (!found.found) {
        r.reached = static_cast<DiscoveryStage>(found.reached);
        r.why = std::move(found.why);
        return r;
    }

    auto mark = std::chrono::steady_clock::now();
    const auto done = [&](DiscoveryStage stage) {
        const auto now = std::chrono::steady_clock::now();
        const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - mark).count();
        r.timings.emplace_back(stage, ms);
        mark = now;
        if (stageDone) stageDone(stage, ms);
    };
    const auto fail = [&](DiscoveryStage stage, std::string why) {
        r.reached = stage;
        r.why = std::move(why);
        return r;
    };

    std::string why;
    Discovery d;
    d.objects = found.found->objects;
    d.layout = found.found->layout;
    d.processEvent = found.found->processEvent;
    const cu::Reflection refl(d.objects, d.layout);

    const auto viewInfo = FindViewInfoLayout(refl);
    if (!viewInfo) return fail(DiscoveryStage::ViewInfo, "MinimalViewInfo has no Location/Rotation/FOV properties");
    d.viewInfo = *viewInfo;
    done(DiscoveryStage::ViewInfo);

    d.renderFunctions = LocalPlayerFunctions(refl, code, module);
    if (d.renderFunctions.empty())
        return fail(DiscoveryStage::LocalPlayer, "no LocalPlayer object or class default is loaded");
    d.localPlayerVirtuals = d.renderFunctions.size();
    const std::uintptr_t player = d.objects.FindPath("/Script/Engine.Player");
    const auto playerController = player ? refl.Find(player, "PlayerController") : std::nullopt;
    if (!playerController) return fail(DiscoveryStage::LocalPlayer, "Player has no PlayerController property");
    const std::int32_t rotation = d.viewInfo.rotation - d.viewInfo.location;
    if (rotation <= 0 || rotation >= 0x80)
        return fail(DiscoveryStage::LocalPlayer, "MinimalViewInfo.Rotation is not a short displacement from Location");
    const auto viewCalls = FindViewCalls(mem, code, module, playerController->offset, rotation);
    done(DiscoveryStage::LocalPlayer);

    d.viewPointSlot = FindGetPlayerViewPointSlot(refl, code, module, viewCalls, why, r.notLoaded);
    if (!d.viewPointSlot) return fail(DiscoveryStage::ViewPoint, why);
    d.viewPointTargets = GetPlayerViewPointTargets(refl, module, d.viewPointSlot);
    if (d.viewPointTargets.empty())
        return fail(DiscoveryStage::ViewPoint, "no PlayerController vtable holds a function at the GetPlayerViewPoint slot");
    for (const ViewCall& c : viewCalls)
        if (c.slot == d.viewPointSlot && d.renderFunctions.insert(c.function).second) ++d.viewCallers;
    done(DiscoveryStage::ViewPoint);

    r.found = std::move(d);
    r.reached = DiscoveryStage::Done;
    return r;
}

std::vector<std::string> Describe(const Discovery& d, const cameraunlock::memory::ModuleMap& module) {
    const auto rva = [&](std::uintptr_t a) { return module.InModule(a) ? Hex(a - module.base) : Hex(a) + " (outside module)"; };
    std::vector<std::string> out = cu::Describe(cu::ReflectionDiscovery{d.objects, d.layout, d.processEvent}, module);
    std::string targets;
    for (std::uintptr_t t : d.viewPointTargets) targets += " " + rva(t);
    out.push_back("GetPlayerViewPoint: vtable slot " + Hex(d.viewPointSlot) + ", implementations at RVA" + targets);
    out.push_back("render view: " + std::to_string(d.localPlayerVirtuals) + " LocalPlayer virtuals and " +
                  std::to_string(d.viewCallers) + " other functions that hand PlayerController a view");
    out.push_back("MinimalViewInfo: Location " + Hex(d.viewInfo.location) + ", Rotation " + Hex(d.viewInfo.rotation) +
                  ", FOV " + Hex(d.viewInfo.fov));
    return out;
}

}  // namespace uht::ue
