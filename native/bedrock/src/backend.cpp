// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <chrono>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "block_lean.h"
#include "camera_hook.h"
#include "config.h"
#include "dev_input.h"
#include "discovery/block_access.h"
#include "discovery/code_resolver.h"
#include "discovery/entity_access.h"
#include "discovery/game_rules.h"
#include "discovery/image_scan.h"
#include "discovery/layout_resolver.h"
#include "feature_log.h"
#include "head_turn.h"
#include "hotkeys.h"
#include "profile.h"
#include "session_policy.h"
#include "trackers.h"

namespace uht::bedrock {
namespace {

namespace log = cameraunlock::logging;

std::wstring ModulePath(HMODULE module) {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring Directory(const std::wstring& path) { return path.substr(0, path.find_last_of(L"\\/")); }
std::wstring FileName(const std::wstring& path) { return path.substr(path.find_last_of(L"\\/") + 1); }

// Everything the hooks and the gates read, found in the running executable.
struct Discovered {
    discovery::ModuleImage image;
    discovery::ResolvedCode code;
    discovery::ResolvedLayout layout;
    discovery::EntityAccess entities;
    discovery::HitEvidence hits;
    discovery::BlockAccess blocks;
    std::vector<discovery::RulesGetter> rules;
    std::vector<discovery::CountRead> counts;
};

// Throws when the image's headers, the camera or its fields cannot be read;
// the rest is best-effort
// and its absence turns features off, which the log says.
void Discover(Discovered& out) {
    const auto started = std::chrono::steady_clock::now();
    if (!discovery::MapRunningImage(out.image)) {
        throw std::runtime_error("could not read the executable's section headers");
    }
    if (!discovery::ResolveCode(out.image, out.code)) {
        throw std::runtime_error(
            "the camera was not found in this build (the log above says which step); the game runs unmodified");
    }
    if (!discovery::ResolveLayout(out.image, out.code.CameraSetup, out.code.Lookup ? out.code.Lookup->Bytes : 0, out.layout)) {
        throw std::runtime_error(
            "the camera's fields were not found in setupCamera (the log above says which); the game runs unmodified");
    }
    discovery::ResolveEntityAccess(out.image, out.code.Lookup, out.entities);
    log::Line("Reading HitResult's layout from the code that writes and reads it...");
    out.hits = discovery::ResolveHitEvidence(out.image);
    discovery::ResolveBlockAccess(out.image, out.hits, out.blocks);
    out.rules = discovery::ResolveGameRules(out.image);
    out.counts = discovery::ResolveCountReads(out.image);
    log::Line("discovery: complete in %lld ms",
              static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now() - started)
                                         .count()));
}

// The feature lines for what the profile and discovery leave on and off. The
// head turn and the crosshair write their own, as they are set up.
void ReportFeatures(const profile::Profile& gameProfile) {
    if (!gameProfile.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (lean::Available()) feature::On("lean-collision");
    else feature::Off("lean-collision", "the lean is not kept out of blocks (the lean line above says why)");
    feature::Off("light-follow", "the Bedrock backend turns no light with the head");
    if (gameProfile.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::Off("ads", uht::profile::AdsOff(gameProfile, "the Bedrock backend reads no aiming state"));
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = Directory(ModulePath(self));
    const std::wstring exe = FileName(ModulePath(nullptr));
    static const profile::Profile gameProfile = profile::Load(dir + L"\\profiles", exe);
    log::Line("profile: %s", gameProfile.source.c_str());
    GameDefaults defaults = uht::profile::Defaults(gameProfile);
    defaults.cutscenesOff = "the Bedrock backend reads no [[gate]] of a profile's, so nothing tells a cutscene apart";
    const Config config = config::Load(dir, defaults);

    static Discovered found;
    Discover(found);

    static view::Trackers trackers(config);
    view::SetTrackingEnabled(config.enable_on_startup);
    view::SetWorldSpaceYaw(config.world_space_yaw);
    if (gameProfile.worldSpaceYaw) view::PinWorldSpaceYaw(*gameProfile.worldSpaceYaw);
    static view::PoseApplier applier(trackers.Of(0));
    applier.SetZoomCompensation(gameProfile.zoom.enabled);
    const bool pvpHolds = uht::profile::PvpGatesHold(gameProfile.anticheat);
    log::Line("gates: menu %s, PvP %s", gameProfile.gates.menu ? "on" : "off", pvpHolds ? "held off" : "let through ([game] anticheat = [])");
    session::Init(found.layout.ClientInstance, std::move(found.rules), std::move(found.hits), std::move(found.counts),
                  pvpHolds);
    head::Init(found.entities);
    if (gameProfile.collision.enabled) {
        lean::Init(found.image, found.entities, found.blocks, gameProfile.collision.radiusCm);
    } else {
        log::Line("lean: the profile turns collision off, so the lean is not kept out of blocks");
    }
    camera::Install(found.code, found.layout, applier, gameProfile);
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, trackers, gameProfile.ads.has_value());
    ReportFeatures(gameProfile);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::bedrock
