// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hw_breakpoint.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#include "dunia_discovery.h"
#include "dunia_light_discovery.h"
#include "dunia_light_hook.h"
#include "dunia_magma_discovery.h"
#include "dunia_pawn_camera.h"
#include "dunia_pawn_camera_discovery.h"
#include "dunia_profile.h"
#include "dunia_ray_discovery.h"
#include "dunia_refusal.h"
#include "dunia_reticle.h"
#include "dunia_reticle_discovery.h"
#include "dunia_sights.h"
#include "dunia_sights_discovery.h"
#include "dunia_state_discovery.h"
#include "dunia_vehicle_camera_discovery.h"
#include "dunia_update.h"
#include "dunia_view_hook.h"
#include "feature_log.h"
#include "hotkeys.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile_shared.h"
#include "trackers.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#endif

#if defined(UHT_DEV_INPUT) && !defined(_WIN64)
namespace uht::duniadev {
void StartProbe(HMODULE self, std::uintptr_t base);
}
#endif

namespace uht {
namespace {

namespace log = cameraunlock::logging;
using dunia::profile::Path;
using dunia::profile::Profile;
using duniarefusal::RefuseIfHooked;

// Injected while the game is still starting, the module holding the engine may
// not be loaded yet.
constexpr auto kStartupWait = std::chrono::minutes(3);
constexpr auto kRetryEvery = std::chrono::seconds(2);

// The camera update, the crosshair's update and the headlight are found by
// decoding the 64-bit builds' code; the 32-bit builds' are not read yet, so
// what hangs off them goes off and says so.
#if defined(_WIN64)
constexpr bool kReadsCameraUpdate = true;
#else
constexpr bool kReadsCameraUpdate = false;
#endif

const cameraunlock::memory::ProcessMemory g_mem;
std::unique_ptr<cameraunlock::memory::LoadedModule> g_module;
std::unique_ptr<view::Trackers> g_trackers;

struct Engine {
    std::wstring module;
    std::unique_ptr<cameraunlock::memory::LoadedModule> image;
    // The 64-bit builds' one builder, or every 32-bit builder in the module.
    std::vector<dunia::Discovery> builders;
};

// The render camera builders in one module: exactly one in a 64-bit build,
// every one with the shape in a 32-bit build (Far Cry 2 has two).
std::vector<dunia::Discovery> Builders(const cameraunlock::memory::ModuleMap& map, std::string& why) {
#if defined(_WIN64)
    dunia::Result r = dunia::Discover(g_mem, map);
    if (!r.found) {
        why = r.why;
        return {};
    }
    return {*r.found};
#else
    dunia::ResultX86 r = dunia::DiscoverX86(g_mem, map);
    why = r.why;
    return r.found;
#endif
}

// Every game module that holds the render camera builder. More than one is a
// build discovery does not understand, and is refused rather than guessed at.
std::optional<Engine> FindEngine(std::string& why) {
    std::vector<Engine> found;
    why.clear();
    for (const auto& [name, handle] : duniarefusal::GameModules()) {
        const std::string narrow = uht::profile::Narrow(name);
        std::unique_ptr<cameraunlock::memory::LoadedModule> image;
        try {
            image = std::make_unique<cameraunlock::memory::LoadedModule>(reinterpret_cast<std::uintptr_t>(handle));
        } catch (const std::runtime_error& e) {
            why += narrow + ": " + e.what() + "; ";
            continue;
        }
        std::string none;
        std::vector<dunia::Discovery> builders = Builders(image->Map(), none);
        if (builders.empty()) {
            why += narrow + ": " + none + "; ";
            continue;
        }
        found.push_back({name, std::move(image), std::move(builders)});
    }
    if (found.size() > 1) {
        std::string names;
        for (const Engine& f : found) names += " " + uht::profile::Narrow(f.module);
        throw std::runtime_error("more than one module holds a render camera builder:" + names);
    }
    if (found.empty()) return std::nullopt;
    return std::move(found.front());
}

long long MsSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

// The engine module, looked for again every kRetryEvery until kStartupWait.
Engine WaitForEngine(HMODULE self, const std::string& game) {
    const auto started = std::chrono::steady_clock::now();
    for (int attempt = 1;; ++attempt) {
        // Injected while the game starts, the other mod may load after the first look.
        duniarefusal::RefuseIfAModIsLoaded(self, game);
        const auto t0 = std::chrono::steady_clock::now();
        std::string why;
        std::optional<Engine> engine = FindEngine(why);
        const long long ms = MsSince(t0);
        if (engine) {
            log::Line("discovery: Dunia in %s, complete in %lld ms (attempt %d)", uht::profile::Narrow(engine->module).c_str(), ms, attempt);
            return std::move(*engine);
        }
        log::Line("discovery: stopped after %lld ms: %s", ms, why.c_str());
        if (std::chrono::steady_clock::now() - started > kStartupWait)
            throw std::runtime_error("HeadStart could not find " + game +
                                     "'s camera in the game's code within 3 minutes, so head tracking is off and the game is unchanged. "
                                     "The last search said: " + why);
        std::this_thread::sleep_for(kRetryEvery);
    }
}

// One discovery, timed and logged: "<name>: discovery complete in N ms" and
// what it found, or "<name>: <what> was not found after N ms: <why>".
template <class Discover, class Describe>
auto Find(const char* name, const char* what, Discover discover, Describe describe) {
    const auto t0 = std::chrono::steady_clock::now();
    auto r = discover();
    const long long ms = MsSince(t0);
    if (r.found) {
        log::Line("%s: discovery complete in %lld ms", name, ms);
        for (const std::string& line : describe(*r.found)) log::Line("%s", line.c_str());
    } else {
        log::Line("%s: %s was not found after %lld ms: %s", name, what, ms, r.why.c_str());
    }
    return r;
}

// A gate names what tells play from a menu: the camera update in the 64-bit
// builds; the player's camera component's update or a player's weapon update
// in the 32-bit ones. A second gate may ask for a single-player game (32-bit)
// or for no PvP round (64-bit).
struct Gates {
    std::optional<Path> play;
    bool single = false;
    bool pvp = false;
};

Gates GatesOf(const Profile& profile) {
    Gates g;
    for (const auto& gate : profile.gates) {
        if (gate.path == Path::SinglePlayer) g.single = true;
        else if (gate.path == Path::PvpRound) g.pvp = true;
        else g.play = gate.path;
    }
    return g;
}

// What the profile asks for besides the view, as found in the engine module.
struct Parts {
    // A module that takes no inline hooks (Far Cry 4) gets none on its camera
    // update, and only breakpoints elsewhere.
    bool breakpointOnly = false;
    // The camera update the wall check, the sights, the crosshair's trace and
    // the 64-bit gate are read from, and why it is not when it is not.
    std::optional<dunia::ray::Query> update;
    std::string noUpdate;
    std::optional<dunia::reticle::Site> reticle;
    // Where the eye's offset is picked, for the sights the camera update does
    // not read (Far Cry 4, Primal).
    std::optional<dunia::sights::Pick> pick;
    std::optional<dunia::light::Headlight> light;
    std::optional<dunia::state::PvpRound> pvp;
    // The vehicle cameras counted as play, and why there are none when the gate
    // asks for them.
    std::optional<dunia::vehicle::Cameras> vehicles;
    std::string noVehicles;
#if !defined(_WIN64)
    std::optional<dunia::reticle::SiteX86> weapon;
    // Far Cry 2's crosshair, and why it is not found when it is not.
    std::optional<dunia::magma::CrosshairX86> magma;
    std::string noMagma;
    std::optional<dunia::pawn::CameraX86> pawnCamera;
    std::optional<dunia::pawn::SingleX86> single;
#endif
};

// The camera update is found with the camera's world ray query. When it is
// not found the features read there go off and the rest runs, except when the
// profile gates on it: the view must not turn in menus, the map and loads.
void FindCameraUpdate(const Profile& profile, Parts& parts) {
    if (!kReadsCameraUpdate) parts.noUpdate = "the 32-bit Dunia builds' camera update is not read yet";
    else if (parts.breakpointOnly) parts.noUpdate = "the game's module takes no inline hook, which its camera update needs";
    if (!kReadsCameraUpdate || parts.breakpointOnly ||
        !(profile.collision.enabled || profile.ads || !profile.gates.empty() || profile.reticle))
        return;
    const std::uintptr_t base = g_module->Map().base;
    const auto ray = Find("ray", "the camera update", [&] { return dunia::ray::Discover(g_mem, g_module->Map(), *g_module); },
                          [&](const auto& f) { return dunia::ray::Describe(f, base); });
    if (ray.found) parts.update = ray.found;
    else parts.noUpdate = "the game's camera update was not found";
}

#if defined(_WIN64)
void RefuseX86OnlyGates(const Profile& profile, const Gates& gates) {
    if (gates.play == Path::PlayerWeapon)
        throw std::runtime_error(profile.source + ": [[gate]] \"player_weapon\" is read in the 32-bit Dunia builds only; this one gates on "
                                 "\"player_camera\"");
    if (gates.single) throw std::runtime_error(profile.source + ": [[gate]] \"single_player\" is read in the 32-bit Dunia builds only");
}
#else
void FindX86Parts(const Profile& profile, const Gates& gates, Parts& parts) {
    const cameraunlock::memory::ModuleMap& map = g_module->Map();
    const std::uintptr_t base = map.base;
    const std::string& game = profile.name;
    if (profile.reticle || gates.play == Path::PlayerWeapon)
        parts.weapon = Find("reticle", "the weapon's update", [&] { return dunia::reticle::DiscoverX86(g_mem, map); },
                            [&](const auto& f) { return dunia::reticle::DescribeX86(f, base); })
                           .found;
    // Far Cry 2 has no weapon reticle update; its crosshair is the Magma
    // HUD's (dunia_magma_discovery.h). A build has one or the other.
    if (profile.reticle) {
        const auto magma = Find("magma", "the HUD's crosshair", [&] { return dunia::magma::DiscoverX86(g_mem, map); },
                                [&](const auto& f) { return dunia::magma::DescribeX86(f, base); });
        parts.magma = magma.found;
        if (!magma.found) parts.noMagma = magma.why;
        if (parts.magma && parts.weapon)
            throw std::runtime_error("HeadStart found both a weapon reticle update and a Magma HUD crosshair in " + game +
                                     "'s code and cannot tell which one draws the crosshair, so head tracking is off and the game is unchanged.");
    }
    // The player's camera update is the gate's, where the sights are read,
    // and, in Far Cry 3's own build, whose pawn's weapon places the crosshair.
    if (gates.play == Path::PlayerCamera || profile.ads || profile.reticle)
        parts.pawnCamera = Find("pawn camera", "the player's camera update", [&] { return dunia::pawn::DiscoverX86(g_mem, map); },
                                [&](const auto& f) { return dunia::pawn::DescribeX86(f, base); })
                               .found;
    if (gates.single) {
        const auto t0 = std::chrono::steady_clock::now();
        const dunia::pawn::SingleResultX86 r = dunia::pawn::DiscoverSinglePlayerX86(g_mem, map);
        const long long ms = MsSince(t0);
        if (!r.found)
            throw std::runtime_error("HeadStart could not find the part of " + game +
                                     "'s code that tells a story game from multiplayer, so head tracking is off and the game is unchanged. (" +
                                     r.why + "; another mod hooking that code would also hide it.)");
        log::Line("single player: discovery complete in %lld ms", ms);
        for (const std::string& line : dunia::pawn::DescribeSinglePlayerX86(*r.found, base)) log::Line("%s", line.c_str());
        parts.single = r.found;
    }
}
#endif

// Every part the profile asks for, found before anything is hooked.
Parts FindParts(const Profile& profile, const Gates& gates) {
    const cameraunlock::memory::ModuleMap& map = g_module->Map();
    const std::uintptr_t base = map.base;
    Parts parts;
#if defined(_WIN64)
    parts.breakpointOnly = ::cameraunlock::hooks::hw_breakpoint::ProtectionDivertedInto(map.base, map.end);
#endif
    FindCameraUpdate(profile, parts);
    // The 64-bit builds look for the crosshair whether or not the camera update
    // is found: Primal's event form places it without a trace.
    if (profile.reticle && kReadsCameraUpdate)
        parts.reticle = Find("reticle", "the weapon's reticle update", [&] { return dunia::reticle::Discover(g_mem, map, *g_module); },
                             [&](const auto& f) { return dunia::reticle::Describe(f, base); })
                            .found;
    // Where the camera update is not found or reads no sights byte (Far Cry 4,
    // Primal), the sights are read where the eye's offset is picked.
    if (kReadsCameraUpdate && profile.ads && !(parts.update && parts.update->sights))
        parts.pick = Find("sights", "the eye offset's pick", [&] { return dunia::sights::Discover(g_mem, map, *g_module); },
                          [&](const auto& f) { return dunia::sights::Describe(f, base); })
                         .found;
#if defined(_WIN64)
    RefuseX86OnlyGates(profile, gates);
    if (gates.play == Path::PlayerOrVehicleCamera && parts.update) {
        const auto cameras = Find("vehicle", "the vehicle cameras", [&] { return dunia::vehicle::Discover(g_mem, map, parts.update->update); },
                                  [&](const auto& f) { return dunia::vehicle::Describe(f, base); });
        const std::optional<std::string> hooked =
            cameras.found ? duniarefusal::HookedInto(map, cameras.found->update) : std::nullopt;
        if (!cameras.found) parts.noVehicles = "the vehicle cameras were not found in the game's code (" + cameras.why + ")";
        else if (hooked) parts.noVehicles = "another mod has already hooked the cameras' own update, with a hook that leads into " + *hooked;
        else parts.vehicles = cameras.found;
    }
    if (gates.pvp)
        parts.pvp = Find("pvp", "the game's PvP round", [&] { return dunia::state::Discover(g_mem, map); },
                         [&](const auto& f) { return dunia::state::Describe(f, base); })
                        .found;
#else
    if (gates.pvp) throw std::runtime_error(profile.source + ": [[gate]] \"pvp_round\" is read in the 64-bit Dunia builds only");
    if (gates.play == Path::PlayerOrVehicleCamera)
        throw std::runtime_error(profile.source + ": [[gate]] \"player_or_vehicle_camera\" is read in the 64-bit Dunia builds only");
    FindX86Parts(profile, gates, parts);
#endif
    if (kReadsCameraUpdate && !profile.follows.empty())
        parts.light = Find("light", "the headlight", [&] { return dunia::light::Discover(g_mem, map); },
                           [&](const auto& f) { return dunia::light::Describe(f, base); })
                          .found;
    return parts;
}

[[noreturn, maybe_unused]] void RefuseUngated(const std::string& game, const std::string& missing) {
    throw std::runtime_error("HeadStart could not find the part of " + game +
                             "'s code that tells it you are playing rather than in a menu or a load, so head tracking is off and the game "
                             "is unchanged. (" + missing + "; another mod hooking that code would also hide it.)");
}

// Every part found is checked for another mod's hooks, and every part the
// profile cannot do without is checked found, before anything is hooked, so a
// refusal leaves the game as it was.
void RefuseBeforeHooking(const Engine& engine, const Parts& parts, const Profile& profile, const Gates& gates) {
    const cameraunlock::memory::ModuleMap& map = g_module->Map();
    const std::string& game = profile.name;
    for (const dunia::Discovery& d : engine.builders) RefuseIfHooked(map, d.builder, "render camera", game);
    if (parts.update) RefuseIfHooked(map, parts.update->update, "camera update", game);
    if (parts.pick) RefuseIfHooked(map, parts.pick->function, "eye offset's pick", game);
    if (parts.reticle) RefuseIfHooked(map, parts.reticle->update, "crosshair update", game);
    if (parts.reticle && parts.reticle->insidePublish) {
        // Discovery follows the jumps in front of the HUD's float2 setter; one
        // that ends outside the game's DLL is another mod's hook on it.
        duniarefusal::RefuseIfOutside(map, parts.reticle->publish, "crosshair publish", game);
        RefuseIfHooked(map, parts.reticle->publish, "crosshair publish", game);
    }
#if !defined(_WIN64)
    if (parts.weapon) {
        RefuseIfHooked(map, parts.weapon->update, "weapon update", game);
        if (!parts.weapon->stackWeapon) RefuseIfHooked(map, parts.weapon->component, "weapon component update", game);
    }
    if (parts.pawnCamera) RefuseIfHooked(map, parts.pawnCamera->update, "camera update", game);
    if (parts.single) RefuseIfHooked(map, parts.single->query, "single-player state", game);
    if (parts.magma) {
        RefuseIfHooked(map, parts.magma->interpolate, "HUD place interpolation", game);
        RefuseIfHooked(map, parts.magma->hudUpdate, "HUD update", game);
    }
    if (gates.play == Path::PlayerWeapon && !parts.weapon)
        RefuseUngated(game, "The player's weapon update was not found, see the reticle: line above");
    if (gates.play == Path::PlayerWeapon && parts.weapon->stackWeapon)
        throw std::runtime_error(profile.source + ": [[gate]] \"player_weapon\" reads the weapon component's update, which " + game +
                                 "'s code does not call the reticle update from; gate on \"player_camera\"");
    if (gates.play == Path::PlayerCamera && !parts.pawnCamera)
        RefuseUngated(game, "The player's camera update was not found, see the pawn camera: line above");
#else
    if (gates.pvp && !parts.pvp)
        throw std::runtime_error("HeadStart could not find the part of " + game +
                                 "'s code that tells it you are in a PvP match, so head tracking is off and the game is unchanged. (See the "
                                 "pvp: line above; another mod hooking that code would also hide it.)");
#endif
    if (parts.light) {
        RefuseIfHooked(map, parts.light->spawn, "headlight spawn", game);
        RefuseIfHooked(map, parts.light->destroy, "headlight removal", game);
        RefuseIfHooked(map, parts.light->setMatrix, "light placement", game);
    }
    if (kReadsCameraUpdate && !parts.update && !profile.gates.empty())
        throw std::runtime_error("HeadStart could not find the part of " + game +
                                 "'s code that tells it you are playing rather than in a menu, the map or a load, so head tracking is "
                                 "off and the game is unchanged. (" + parts.noUpdate +
                                 ", see the ray: line above; another mod hooking that code would also hide it.)");
#if defined(_WIN64)
    // A module that takes no inline hooks gets only the event form's
    // crosshair (by a breakpoint).
    if (profile.reticle && parts.reticle && !parts.reticle->event && parts.breakpointOnly)
        throw std::runtime_error("HeadStart found " + game +
                                 "'s crosshair update, but the crosshair update needs an inline hook and this game's module takes none, so head tracking is off and the game is "
                                 "unchanged. Remove [reticle] from the profile to track the head with the crosshair left at the middle.");
#endif
}

// The sights are read by the camera update from a byte of its owner's, or
// where the eye's offset is picked (the 32-bit builds' camera update, Far Cry
// 4's and Primal's pick), wherever discovery found them. The reader, empty
// where none was found, with why in `noSights`.
std::function<bool()> InstallSights(const Profile& profile, const Parts& parts, bool updateSights, std::string& noSights) {
#if defined(_WIN64)
    if (updateSights) return &duniaupdate::SightsUp;
    if (profile.ads && parts.pick) {
        duniasights::Install(*parts.pick, parts.breakpointOnly);
        return &duniasights::SightsUp;
    }
    noSights = (parts.update ? std::string("the game's camera update reads no sights byte that HeadStart knows") : parts.noUpdate) +
               ", and the pick of the eye's offset was not found, so the sights are not read";
    return {};
#else
    (void)updateSights;
    if (profile.ads && parts.pawnCamera && parts.pawnCamera->sights) return &duniapawn::SightsUp;
    if (!parts.pawnCamera) noSights = "the player's camera update was not found, so the sights are not read";
    else noSights = "the player's camera update tests no sights bit that HeadStart knows, so the sights are not read";
    return {};
#endif
}

#if !defined(_WIN64)
void InstallX86Parts(HMODULE self, const Profile& profile, const Parts& parts, bool pawnSights) {
    if (parts.weapon && !(parts.weapon->stackWeapon && !parts.pawnCamera)) duniareticle::InstallX86(*parts.weapon, profile.reticle.has_value());
    if (parts.pawnCamera) duniapawn::InstallX86(*parts.pawnCamera, pawnSights);
    if (parts.single) duniapawn::InstallSinglePlayerX86(*parts.single);
#if defined(UHT_DEV_INPUT)
    duniadev::StartProbe(self, g_module->Map().base);
#else
    (void)self;
#endif
    if (parts.magma) duniareticle::InstallMagmaX86(*parts.magma, profile.reticle->distanceCm);
    if (!profile.reticle)
        feature::Off("crosshair", "no profile says how this game places its crosshair");
    else if (!parts.weapon && !parts.magma)
        hold::Missing("crosshair", "neither the player's weapon update nor the HUD's crosshair was found in the game's code (" + parts.noMagma + ")");
    else if (parts.weapon && parts.weapon->stackWeapon && !parts.pawnCamera && !parts.magma)
        hold::Missing("crosshair", "the player's camera update, which says whose weapon is the player's, was not found");
    else
        feature::On("crosshair");
}
#else
void InstallCrosshair(const Profile& profile, const Parts& parts) {
    if (!profile.reticle) {
        feature::Off("crosshair", "no profile says how this game places its crosshair");
    } else if (!parts.reticle) {
        hold::Missing("crosshair", "the weapon's crosshair update was not found in the game's code");
    } else if (!parts.update && !parts.reticle->event) {
        hold::Missing("crosshair", parts.noUpdate + ", and the crosshair is placed from the shot traced there");
    } else {
        duniareticle::Install(*parts.reticle, profile.reticle->distanceCm, parts.breakpointOnly);
        feature::On("crosshair");
    }
}
#endif

void InstallLight(const Profile& profile, const Parts& parts, const Config& config) {
    if (profile.follows.empty()) {
        feature::Off("light-follow", "no profile has the headlight follow the head");
    } else if (!kReadsCameraUpdate) {
        feature::Off("light-follow", "the 32-bit Dunia builds' headlight is not read yet, so it stays pointed where the body faces");
    } else if (!parts.light) {
        feature::Off("light-follow", "the headlight was not found in the game's code, so it stays pointed where the body faces");
    } else {
        dunialight::Install(*parts.light, config.light.multiplier);
        feature::On("light-follow");
    }
}

// Hooks every part found and logs each feature on or off, the view last but
// the light; returns whether the sights are read.
bool Install(HMODULE self, const Engine& engine, const Parts& parts, const Profile& profile, const Config& config) {
    const bool updateSights = profile.ads && parts.update && parts.update->sights;
    if (parts.update) {
        duniaupdate::Options options;
        const bool castable = parts.update->uncastable.empty();
        if (profile.collision.enabled && castable) options.leanRadiusCm = profile.collision.radiusCm;
        options.sights = updateSights;
        // The event form takes the shot as far away and asks for no trace.
        options.aim = castable && parts.reticle.has_value() && !parts.reticle->event;
        if (!castable && parts.reticle && !parts.reticle->event)
            log::Line("reticle: %s, so with the eye moved the crosshair is placed for a shot at the profile's distance, not traced",
                      parts.update->uncastable.c_str());
        options.pvp = parts.pvp;
        options.vehicles = parts.vehicles;
        const std::string notHooked = duniaupdate::Install(*parts.update, options);
        const std::string& noVehicles = parts.vehicles ? notHooked : parts.noVehicles;
        if (!noVehicles.empty()) feature::Off("vehicle-cameras", noVehicles + ", so head tracking stops while a vehicle's own camera is in use");
        else if (parts.vehicles) feature::On("vehicle-cameras");
    }
    std::string noSights;
    std::function<bool()> sightsUp = InstallSights(profile, parts, updateSights, noSights);
#if !defined(_WIN64)
    InstallX86Parts(self, profile, parts, static_cast<bool>(sightsUp));
#else
    (void)self;
    InstallCrosshair(profile, parts);
#endif
    if (!profile.collision.enabled) feature::Off("lean-collision", "the profile turns collision off");
    else if (!parts.update) feature::Off("lean-collision", parts.noUpdate + ", so a lean is not kept out of walls");
    else if (!parts.update->uncastable.empty()) feature::Off("lean-collision", parts.update->uncastable + ", so a lean is not kept out of walls");
    else feature::On("lean-collision");
    if (!profile.ads) feature::Off("ads", uht::profile::AdsOff(profile, "no profile says where this game keeps the sights"));
    else if (!sightsUp) feature::Off("ads", noSights);
    else feature::On("ads");
    const bool sights = static_cast<bool>(sightsUp);
    // Where the sights are not read, the view and the aim-mode key work as for
    // a profile with no [ads].
    Profile viewProfile = profile;
    if (!sights) viewProfile.ads.reset();
    duniaview::Install(engine.builders, g_module->Map(), g_trackers->Of(0), config, viewProfile, std::move(sightsUp));
    InstallLight(profile, parts, config);
    feature::Off("head", "the Dunia backend does not turn the character's head");
    if (profile.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    return sights;
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);
    std::wstring exe = cameraunlock::os::ModuleFilePath(nullptr);
    exe = exe.substr(exe.find_last_of(L"\\/") + 1);
    const Profile profile = dunia::profile::Load(dir + L"\\profiles", exe);
    uht::GameDefaults defaults = uht::profile::Defaults(profile);
    defaults.cutscenesOff = "the Dunia gates read whether the player's camera or weapon updates, whether the game is single player and "
                            "whether it is in a PvP round, and none of that is a test for a cutscene";
    const Config config = config::Load(dir, defaults);
    log::Line("profile: %s %s", profile.source.c_str(), profile.name.c_str());

    Engine engine = WaitForEngine(self, profile.name);
    const std::uintptr_t base = engine.image->Map().base;
    for (const dunia::Discovery& d : engine.builders)
        for (const std::string& line : dunia::Describe(d, base)) log::Line("%s", line.c_str());
    g_module = std::move(engine.image);
    g_trackers = std::make_unique<view::Trackers>(config);

    duniarefusal::RefuseIfAModIsLoaded(self, profile.name);
    const Gates gates = GatesOf(profile);
    const Parts parts = FindParts(profile, gates);
    RefuseBeforeHooking(engine, parts, profile, gates);
    const bool sights = Install(self, engine, parts, profile, config);
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
#endif
    hotkeys::Register(config, *g_trackers, sights);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
}

}  // namespace uht
