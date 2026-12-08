// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <exception>
#include <functional>
#include <memory>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "config.h"
#include "dti.h"
#include "feature_log.h"
#include "hook.h"
#include "hotkeys.h"
#include "image.h"
#include "profile.h"
#include "props.h"
#ifndef _WIN64
#include "lean.h"
#include "reticle.h"
#endif
#include "trackers.h"
#include "view.h"
#ifdef UHT_DEV_INPUT
#ifndef _WIN64
#include "dev_census.h"
#endif
#include "dev_watch.h"
#include "dev_input.h"
#endif

namespace uht::mtf {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

std::unique_ptr<uht::view::Trackers> g_trackers;
std::unique_ptr<image::Image> g_image;
std::unique_ptr<dti::Registry> g_registry;

// How the classes register their fields, and uCamera's fields as its own
// createProperty registers them, for the log.
void LogCameraFields(const image::Image& img, const dti::Registry& reg, const dti::Class& camera) {
    const dti::PropertySchema& schema = reg.Properties();
    log::Line("game: createProperty at slot %d, its entry's type +0x%X and field +0x%X after the name; %zu type names", schema.slot,
              schema.typeAfter, schema.fieldAfter, schema.types.size());
    std::uintptr_t fn = 0;
    if (!img.Ptr(dti::Slot(camera.vtables.front(), schema.slot), fn)) throw std::runtime_error("uCamera's createProperty slot cannot be read");
    for (const auto& [name, f] : props::Read(img, fn, schema))
        log::Line("game: uCamera.%s at +0x%X (type 0x%X, %s)", name.c_str(), f.offset, f.code, props::TypeName(schema, f.code).c_str());
}

// What the profile turns on, and why each part it leaves off is off.
void LogFeatures(const profile::Profile& prof) {
    if (prof.head) feature::On("head");
    else feature::Off("head", "no profile names the player's neck and head joints");
    if (prof.reticle) feature::On("crosshair");
    else feature::Off("crosshair", "no profile names the game's crosshair");
    feature::Off("light-follow", "the MT Framework backend does not turn a carried light with the head yet");
    if (prof.collision.enabled) feature::On("lean-collision");
    else feature::Off("lean-collision", "the profile turns the wall check off, so a lean can go through walls");
    if (prof.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (prof.firstPerson) feature::On("first-person");
    else feature::Off("first-person", "no profile names the joint to see from");
    if (prof.ads && view::ReadsAim()) feature::On("ads");
    else if (prof.ads) feature::Off("ads", "the profile's [ads] was not found in the game");
    else feature::Off("ads", uht::profile::AdsOff(prof, "no profile says when the sights are up"));
    if (!prof.gates.empty()) feature::On("gates");
    else feature::Off("gates", "no profile says when the view is the player's");
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    const std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    const profile::Profile prof = profile::Load(dir + L"\\profiles", exe.substr(exe.find_last_of(L"\\/") + 1));
    log::Line("profile: %s (%s)", prof.name.c_str(), prof.source.c_str());
    const auto started = GetTickCount64();
    g_image = std::make_unique<image::Image>(image::Image::Running());
    g_registry = std::make_unique<dti::Registry>(dti::Registry::Read(*g_image));
#ifdef UHT_DEV_INPUT
    dev::WriteClasses(dir, *g_image, *g_registry);
#endif
    const dti::Class* camera = g_registry->Named("uCamera");
    log::Line("game: %zu classes in the registry, uCamera's DTI at %s with %zu vtables, getDTI at vtable slot %d, in %llu ms", g_registry->Count(),
              g_image->Name(camera->dti).c_str(), camera->vtables.size(), g_registry->GetDtiSlot(), GetTickCount64() - started);
    LogCameraFields(*g_image, *g_registry, *camera);
    GameDefaults defaults = uht::profile::Defaults(prof);
    defaults.firstPerson = prof.firstPerson.has_value();
    if (defaults.firstPerson) defaults.firstPersonKey = prof.firstPerson->key;
    const Config config = config::Load(dir, defaults);
    uht::view::SetTrackingEnabled(config.enable_on_startup);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    g_trackers = std::make_unique<uht::view::Trackers>(config, prof.players.viewports);
    auto& hm = hooks::HookManager::Instance();
    cameraunlock::hooks::InitializeHooksOrThrow();
    // Before the dev census, which patches the vtables the view reads.
    // A part that cannot be installed leaves none of the others hooked: a
    // posed camera with no toggle key would be worse than the game's own.
    try {
#ifdef _WIN64
        // The wall check and a crosshair of sprites or parts are found by the shapes of 32-bit code (lean_find.h, reticle_find.h).
        if (prof.collision.enabled)
            throw std::runtime_error("[collision] finds the camera's wall check in 32-bit code only; the profile must turn it off for a 64-bit game");
        if (prof.reticle && prof.reticle->gui.empty())
            throw std::runtime_error("[reticle] sprites and parts find the HUD's crosshair in 32-bit code only; a 64-bit game takes [reticle] gui");
        log::Line("lean: [collision] is off in the profile, so a lean can go through walls");
        view::Install(*g_image, *g_registry, *g_trackers, config, prof, uht::view::LeanQuery{});
#else
        if (prof.collision.enabled) lean::Install(*g_image, *g_registry, prof.collision);
        else log::Line("lean: [collision] is off in the profile, so a lean can go through walls");
        // Before the view, whose [ads] may read the crosshair's sprites. A crosshair HUD ([reticle] gui) is the view's.
        if (prof.reticle && prof.reticle->gui.empty()) 
            reticle::Install(*g_image, *g_registry, *prof.reticle, prof.players.viewports > 1 ? prof.firstPerson->follow : std::string());
        view::Install(*g_image, *g_registry, *g_trackers, config, prof, lean::Query());
#endif
    } catch (...) {
        if (const auto s = hm.DisableAllHooks(); s != hooks::HookStatus::Ok)
            log::Line("backend: the hooks could not all be taken off: %s", hooks::HookStatusToString(s));
        try {
            g_pointedVtables.RestoreAll();
        } catch (const std::exception& e) {
            log::Line("backend: %s", e.what());
        }
        throw;
    }
    LogFeatures(prof);
#ifdef UHT_DEV_INPUT
    uht::dev::StartIsolatedInputIfAsked(dir);
    // The census patches vtables and hooks Present: only when asked for.
#ifndef _WIN64
    if (GetFileAttributesW((dir + L"\\census.on").c_str()) != INVALID_FILE_ATTRIBUTES) dev::StartCensus(dir, *g_image, *g_registry);
#endif
    dev::StartWatch(dir, *g_image, *g_registry);
#endif
    hotkeys::Register(config, *g_trackers, view::ReadsAim(), prof.firstPerson ? std::function<void()>(&view::ToggleFirstPerson) : std::function<void()>());
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht::mtf
