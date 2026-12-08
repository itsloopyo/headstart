// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_game.h"

#include <algorithm>
#include <stdexcept>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "cry_actor.h"
#include "cry_code.h"
#include "cry_cursor_sites.h"
#include "cry_expansion.h"
#include "cry_framework.h"
#include "cry_named.h"
#include "cry_pass.h"

namespace uht::cry {

namespace {

std::uint32_t Rva(const Module& m, std::uintptr_t at) { return static_cast<std::uint32_t>(at - m.base()); }

void FindPass(const Module& m, const Discovery& core, std::uintptr_t assign, const profile::Profile& profile, Game& g) {
    if (!profile.passInfo) {
        g.pass.builderWhy = g.pass.renderingCameraWhy = g.pass.cullPrepWhy = "the profile's [view] pass_info is off";
    } else if (!g.cameraSize) {
        g.pass.builderWhy = g.pass.renderingCameraWhy = g.pass.cullPrepWhy = "sizeof(CCamera) was not found";
    } else if (const auto builder = FindPassInfo(m, core, g.pass.builderWhy)) {
        g.pass.builder = Rva(m, *builder);
        std::string why;
        if (const auto field = FindPassCameraField(m, *builder, why)) {
            if (const auto camera = FindRenderingCamera(m, assign, *field, g.pass.renderingCameraWhy))
                g.pass.renderingCamera = Rva(m, *camera);
            if (const auto prep = FindCullPrep(m, *field, g.pass.cullPrepWhy)) g.pass.cullPrep = Rva(m, *prep);
        } else {
            g.pass.renderingCameraWhy = g.pass.cullPrepWhy = why;
        }
    } else {
        g.pass.renderingCameraWhy = g.pass.cullPrepWhy = "the pass info builder was not found";
    }
}

// `paused`, `cutscene`, `dead`, `health` and `weapon_zoomed`, read through the framework.
void FindEngineValues(const Module& m, Game& g) {
    if (!g.framework) {
        g.missing["paused"] = g.missing["cutscene"] = g.missing["dead"] = g.missing["health"] = g.missing["weapon_zoomed"] =
            "the framework was not found";
        return;
    }
    using Finder = std::optional<value::Chain> (*)(const Module&, const Framework&, std::string&);
    for (const auto& [name, find] : {std::pair<const char*, Finder>{"paused", &FindPaused},
                                     std::pair<const char*, Finder>{"cutscene", &FindCutscene},
                                     std::pair<const char*, Finder>{"dead", &FindDead},
                                     std::pair<const char*, Finder>{"health", &FindHealth}}) {
        std::string why;
        if (auto chain = find(m, *g.framework, why)) g.values[name] = std::move(*chain);
        else g.missing[name] = why;
    }
    // A build that keeps the game in its own DLL (Crysis CryGame.dll) has the
    // zoom node there, not beside the framework: the backend looks again.
    std::string why;
    if (auto chain = FindZoomed(m, m, *g.framework, why)) g.values["weapon_zoomed"] = std::move(*chain);
    else g.missing["weapon_zoomed"] = why;
}

// What the profile names: the HUD crosshair and world projection, the light
// worn on the head and the Flash reticle.
void FindNamedFeatures(const Module& m, const Discovery& core, const profile::Profile& profile, Game& g) {
    if (profile.hudCursor) g.hudCursor = FindHudCursor(m, *profile.hudCursor, g.hudCursorWhy);
    else g.hudCursorWhy = "the profile has no [hud_cursor]";
    if (!profile.hudProjection) g.hudProjectionWhy = "the profile has no [hud_projection]";
    else g.hudProjection = FindHudProjection(m, profile.hudProjection->classes, core.getViewCameraSlot, g.hudProjectionWhy);
    if (profile.headLight)
        g.headLight = FindHeadLight(m, profile.headLight->component, profile.headLight->brightness, g.headLightWhy);
    else g.headLightWhy = "the profile names no light worn on the head ([light] component and brightness)";
    if (profile.flashReticle)
        g.flashReticle = FindFlashReticle(m, profile.flashReticle->function, profile.flashReticle->yVariable, g.flashReticleWhy);
    else g.flashReticleWhy = "the profile has no [flash_reticle]";
}

void FindTracked(const Module& m, const Discovery& core, const profile::Profile& profile, Game& g) {
    if (!profile.tracked) {
        g.trackedCallWhy = "the profile's [view] names no tracked call";
        return;
    }
    const auto tracked = FindTrackedCall(m, profile.tracked->name, profile.tracked->callers, g.trackedCallWhy);
    if (!tracked) return;
    // Without the clean call the aim pick inside the tracked call would pick
    // along the head, so neither goes in.
    std::string why;
    if (const auto clean = FindCleanCall(m, *tracked, core.getViewCameraSlot, why)) {
        g.trackedCall = Rva(m, *tracked);
        g.cleanCall = Rva(m, *clean);
    } else {
        g.trackedCallWhy = "the call inside it handed the game's own camera was not found: " + why;
    }
}

// CryEngine 1's own values and recipes (Far Cry, src/cry1) are a profile
// mistake here, not something discovery can miss.
void RefuseCryEngine1(const profile::Profile& profile) {
    for (const auto& [name, recipe] : profile.recipes)
        if (!recipe.lua.empty())
            throw std::runtime_error("[values." + name + "] is a Lua expression, CryEngine 1's recipe (Far Cry); this engine's values are expansion states");
    const auto readsMenu = [&](const std::string& path) { return path == "menu"; };
    for (const auto& gate : profile.gates) {
        const std::vector<std::string> read = profile::Reads(gate);
        if (std::any_of(read.begin(), read.end(), readsMenu))
            throw std::runtime_error("gate '" + gate.reason + "' reads menu, CryEngine 1's IGame::IsInMenu (Far Cry), which this engine has not");
    }
    if (profile.ads && std::any_of(profile.ads->aiming.begin(), profile.ads->aiming.end(), readsMenu))
        throw std::runtime_error("[ads] reads menu, CryEngine 1's IGame::IsInMenu (Far Cry), which this engine has not");
}

}  // namespace

Game DiscoverGame(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& map, const Discovery& core,
                  const profile::Profile& profile) {
    const std::vector<Code> code = ReadCode(mem, module);
    const Module m{mem, module, map, code};
    Game g;
    // A SetViewCamera that copies with memcpy has no CCamera::operator= to read.
    const std::optional<std::uint32_t> copied = CopiedCameraSize(m, core);
    const std::uintptr_t assign = copied ? 0 : CameraAssign(m, core);
    if (copied && *copied > profile::kMaxCameraSize)
        g.cameraSizeWhy = "SetViewCamera copies " + Hex(*copied) + " bytes, more than a CCamera is";
    else if (copied) g.cameraSize = *copied;
    else if (const auto size = FindCameraSize(m, assign, g.cameraSizeWhy)) g.cameraSize = *size;
    FindPass(m, core, assign, profile, g);
    if (!profile.magnetism) g.magnetismTestWhy = "the profile has no [magnetism]";
    else if (const auto test = FindMagnetismTest(m, profile.magnetism->width, profile.magnetism->height, g.magnetismTestWhy))
        g.magnetismTest = Rva(m, *test);
    g.framework = FindFramework(m, g.frameworkWhy);
    if (!profile.headLook) g.lookIkWhy = "the profile's [head] look is off";
    else if (!g.framework) g.lookIkWhy = "the framework was not found";
    else g.lookIk = FindLookIk(m, *g.framework, g.lookIkWhy);
    FindEngineValues(m, g);
    FindNamedFeatures(m, core, profile, g);
    FindTracked(m, core, profile, g);
    if (!profile.occlusionPrep) g.occlusionPrepWhy = "the profile's [view] occlusion_prep is off";
    else if (!g.cameraSize) g.occlusionPrepWhy = "sizeof(CCamera) was not found (" + g.cameraSizeWhy + ")";
    else if (const auto prep = FindOcclusionPrep(m, g.occlusionPrepWhy)) g.occlusionPrep = Rva(m, *prep);
    RefuseCryEngine1(profile);
    FindExpansionStates(m, g.framework, profile.recipes, g.values, g.missing);
    return g;
}

Game DiscoverFramework(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& map, const profile::Profile& profile) {
    const std::vector<Code> code = ReadCode(mem, module);
    const Module m{mem, module, map, code};
    Game g;
    g.framework = FindFramework(m, g.frameworkWhy);
    if (!profile.headLook) g.lookIkWhy = "the profile's [head] look is off";
    else if (!g.framework) g.lookIkWhy = "the framework was not found";
    else g.lookIk = FindLookIk(m, *g.framework, g.lookIkWhy);
    FindEngineValues(m, g);
    RefuseCryEngine1(profile);
    FindExpansionStates(m, g.framework, profile.recipes, g.values, g.missing);
    return g;
}

std::vector<std::string> Describe(const Game& g, std::uintptr_t base) {
    std::vector<std::string> out;
    out.push_back(g.cameraSize ? "sizeof(CCamera) " + Hex(g.cameraSize) : "sizeof(CCamera) not found (" + g.cameraSizeWhy + ")");
    const auto found = [&](const char* what, std::uint32_t at, const std::string& why) {
        out.push_back(at ? std::string(what) + " at RVA " + Hex(at) : std::string(what) + " not found (" + why + ")");
    };
    found("the pass info builder", g.pass.builder, g.pass.builderWhy);
    found("the rendering camera", g.pass.renderingCamera, g.pass.renderingCameraWhy);
    found("the occlusion prep", g.pass.cullPrep, g.pass.cullPrepWhy);
    found("the interaction magnetism's screen box test", g.magnetismTest, g.magnetismTestWhy);
    if (g.framework)
        out.push_back("the game framework in the global at RVA " + Hex(g.framework->global - base) + ", vtable at RVA " +
                      Hex(g.framework->vtable - base) + ", GetClientActor +" + Hex(g.framework->getClientActor) +
                      (g.framework->getClientEntity ? ", GetClientEntity +" + Hex(*g.framework->getClientEntity)
                                                    : ", GetClientEntity not found (" + g.framework->clientEntityWhy + ")"));
    else
        out.push_back("the game framework not found (" + g.frameworkWhy + ")");
    if (g.lookIk)
        out.push_back("the player's look blender: " + value::Text(g.lookIk->chain) + ", its Prepare at RVA " +
                      Hex(g.lookIk->prepare) + " (vtable +" + Hex(g.lookIk->prepareSlot) + ") and SetTarget at RVA " +
                      Hex(g.lookIk->setTarget) + " (vtable +" + Hex(g.lookIk->setTargetSlot) + ")");
    else out.push_back("the player's look blender not found (" + g.lookIkWhy + ")");
    if (g.hudCursor) {
        std::string returns;
        for (const std::uint32_t r : g.hudCursor->returns) returns += " " + Hex(r);
        out.push_back("the HUD cursor setter at RVA " + Hex(g.hudCursor->setter) + ", crosshair calls returning to" +
                      returns + "; the renderer in the global at RVA " + Hex(g.hudCursor->renderer) + ", width +" +
                      Hex(g.hudCursor->widthSlot) + ", height +" + Hex(g.hudCursor->heightSlot));
    } else {
        out.push_back("the HUD cursor not found (" + g.hudCursorWhy + ")");
    }
    if (g.hudProjection) {
        std::string projectors, returns;
        for (const std::uint32_t p : g.hudProjection->projectors) projectors += " " + Hex(p);
        for (const std::uint32_t r : g.hudProjection->returns) returns += " " + Hex(r);
        out.push_back("the HUD's world projection: vtable +" + Hex(g.hudProjection->slot) +
                      " of the object in the global at RVA " + Hex(g.hudProjection->renderer) + ", one of the functions at" +
                      projectors + ", which read the view camera through the global at RVA " +
                      Hex(g.hudProjection->system) + "; called from the HUD returning to" + returns);
    } else {
        out.push_back("the HUD's world projection not found (" + g.hudProjectionWhy + ")");
    }
    if (g.headLight)
        out.push_back("the head light's setter at RVA " + Hex(g.headLight->capture) + ", its entity at +" +
                      Hex(g.headLight->entityOffset) + ", its class's vtable at RVA " + Hex(g.headLight->classVtable) +
                      ", IEntity::SetPosRotScale at RVA " + Hex(g.headLight->setPosRotScale) + ", its transform at +" +
                      Hex(g.headLight->transform));
    else out.push_back("the head light not found (" + g.headLightWhy + ")");
    if (g.flashReticle)
        out.push_back("the Flash reticle's element getter at RVA " + Hex(g.flashReticle->element) + ", its call at RVA " +
                      Hex(g.flashReticle->call) + ", its height at +" + Hex(g.flashReticle->yOffset) +
                      " in the block the global at RVA " + Hex(g.flashReticle->yBlock) + " points to");
    else out.push_back("the Flash reticle not found (" + g.flashReticleWhy + ")");
    if (g.trackedCall)
        out.push_back("the tracked call at RVA " + Hex(g.trackedCall) + ", the call inside it handed the game's own camera "
                      "at RVA " + Hex(g.cleanCall));
    else out.push_back("the tracked call not found (" + g.trackedCallWhy + ")");
    found("the coverage buffer prep", g.occlusionPrep, g.occlusionPrepWhy);
    for (const auto& [name, chain] : g.values) out.push_back("value " + name + ": " + value::Text(chain));
    for (const auto& [name, why] : g.missing) out.push_back("value " + name + " not found (" + why + ")");
    return out;
}

}  // namespace uht::cry
