// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "aim_hold.h"
#include "config.h"
#ifdef UHT_DEV_INPUT
#include "dev_input.h"
#include "dev_shots.h"
#endif
#include "discovery.h"
#include "engine_trace.h"
#include "entities.h"
#include "feature_log.h"
#include "flashlight.h"
#include "hotkeys.h"
#include "image.h"
#include "interfaces.h"
#include "missing_texture.h"
#include "profile.h"
#include "reticle.h"
#include "view_hook.h"

namespace uht {
namespace {

namespace log = cameraunlock::logging;

// Injected at launch, the backend can be in before the engine has loaded the
// mod's client.dll.
constexpr auto kStartupWait = std::chrono::minutes(3);
constexpr auto kPollEvery = std::chrono::milliseconds(250);

HMODULE WaitForModule(const wchar_t* name) {
    const auto started = std::chrono::steady_clock::now();
    while (true) {
        if (const HMODULE m = GetModuleHandleW(name)) return m;
        if (std::chrono::steady_clock::now() - started > kStartupWait)
            throw std::runtime_error("the game did not load its client.dll and engine.dll within 3 minutes");
        std::this_thread::sleep_for(kPollEvery);
    }
}

// The hook reads these for as long as the game runs.
std::optional<source::Image> g_client, g_engine, g_surfaceImage;
std::optional<source::EngineVGui> g_vgui;
std::optional<source::Surface> g_surface;
std::optional<source::EngineClient> g_engineClient;
std::optional<source::SplitScreen> g_split;
std::optional<source::Entities> g_entities;
std::optional<source::EngineTrace> g_trace;
std::unique_ptr<view::Trackers> g_trackers;

unsigned Rva(const source::Image& image, source::Va va) { return static_cast<unsigned>(va - image.Base()); }

const source::Image& SurfaceImage() {
    if (!g_surfaceImage) g_surfaceImage.emplace(reinterpret_cast<std::uintptr_t>(WaitForModule(L"vguimatsurface.dll")));
    return *g_surfaceImage;
}

std::vector<source::Va> SurfaceMethods(void* surface) {
    return SurfaceImage().Methods(*static_cast<const source::Va*>(surface), 256);
}

void OpenEntities() {
    g_entities.emplace(*g_client);
    log::Line("entities: %zu client classes, the handle proxy at RVA 0x%x", g_entities->ClassCount(),
              Rva(*g_client, g_entities->HandleProxy()));
    const source::EntityListMethods& l = g_entities->ListSlots();
    log::Line("entities: entity list slots: GetClientNetworkable %d, NetworkableFromHandle %d, UnknownFromHandle %d, GetClientEntity %d, "
              "EntityFromHandle %d", l.networkable, l.networkableFromHandle, l.unknownFromHandle, l.entity, l.entityFromHandle);
}

// Follows the engine's split-screen manager where it has one.
void FollowSplitScreen(const Config& config) {
    std::string noSplit;
    const source::SplitScreenMethods split =
        source::FindSplitScreen(*g_engine, g_engine->Methods(g_engineClient->Vtable()), noSplit);
    if (split.vtable) {
        g_split.emplace(*g_engine, split);
        log::Line("split screen: CSplitScreen at RVA 0x%x, GetActiveSplitScreenPlayerSlot RVA 0x%x, GetSplitScreenPlayerEntity RVA 0x%x; "
                  "each local player's view takes the tracker on UdpPort plus its slot (%d to %d)",
                  Rva(*g_engine, split.vtable), Rva(*g_engine, split.getActive), Rva(*g_engine, split.playerEntity), config.udp_port,
                  config.udp_port + view::Trackers::kMaxPlayers - 1);
    } else if (split.engineHasOne) {
        // Followed wrongly, both halves would take one player's head.
        throw std::runtime_error("the engine has split screen, but its manager is not where the backend looks: " + noSplit);
    } else {
        log::Line("split screen: none (%s)", noSplit.c_str());
    }
}

// The paths a profile's gates, sights and zoom read.
struct ProfilePaths {
    std::vector<const source::Path*> onEntities;
    bool rules = false;  // some path reads the game rules
};

ProfilePaths PathsOf(const source::Profile& profile) {
    ProfilePaths paths;
    const auto add = [&](const source::Path& p) {
        if (source::OnEntity(p)) paths.onEntities.push_back(&p);
        paths.rules = paths.rules || p.root == "rules";
    };
    for (const source::Gate& gate : profile.gates) {
        add(gate.path);
        for (const source::Path& p : gate.unless) add(p);
        for (const source::Path& p : gate.unlessAny) add(p);
    }
    if (profile.ads)
        for (const source::Path& p : profile.ads->aiming) add(p);
    if (profile.zoom.base) add(*profile.zoom.base);
    return paths;
}

// Opens the client's entities for the profile's entity paths. Throws when one
// names a property no client class has.
void OpenEntitiesFor(const source::Profile& profile, const std::vector<const source::Path*>& paths) {
    OpenEntities();
    for (const source::Path* p : paths)
        for (const std::string& name : p->props)
            if (!g_entities->Names(name))
                throw std::runtime_error(profile.source + ": " + p->text + " names " + name + ", which no table of any client class has");
    for (const source::Gate& gate : profile.gates)
        log::Line("gate: %s%s holds the pose off as '%s'", gate.path.text.c_str(),
                  gate.unless.empty() && gate.unlessAny.empty() ? "" : " (with unless)", gate.reason.c_str());
    if (profile.ads) {
        std::string any;
        for (const source::Path& p : profile.ads->aiming) any += (any.empty() ? "" : " or ") + p.text;
        log::Line("ads: sights are up while %s; the aim mode says what that does", any.c_str());
    }
}

// The game rules' function a profile's rules. path reads. Throws when this
// client.dll has none.
source::GameRules FindGameRules(const source::Profile& profile) {
    std::string why;
    const source::Va f = source::FindPlayerControlledZombies(*g_client, why);
    if (!f) throw std::runtime_error(profile.source + " reads rules.player_controlled_zombies, which this client.dll has not: " + why);
    source::GameRules rules;
    rules.playerControlledZombies = reinterpret_cast<source::GameRules::Query>(static_cast<std::uintptr_t>(f));
    // Not called here: the client may not have set up its ConVars yet, and the game reads its rules on its own thread.
    log::Line("rules: CTerrorGameRules::HasPlayerControlledZombies at RVA 0x%x", Rva(*g_client, f));
    return rules;
}

// The ways the game's crosshair was found to be drawn, and why the others
// were not.
struct Crosshairs {
    source::Va getDrawPosition = 0;
    source::PaintedCrosshair painted;
    // Black Mesa: the weapon draws its crosshair on vgui's surface.
    source::Va weaponPaint = 0;
    source::SurfaceDraws surfaceDraws;
    void* surface = nullptr;
    // Vampire: The Masquerade - Bloodlines: CTargeted::Paint centres it on the screen size getters.
    source::TargetedCrosshair targeted;
    std::string noCrosshair, noPainted, noWeaponDrawn, noTargeted;

    bool Any() const { return getDrawPosition || !painted.paints.empty() || weaponPaint || targeted.paint; }
};

Crosshairs FindCrosshairs(bool wanted) {
    Crosshairs c;
    c.getDrawPosition = source::FindCrosshair(*g_client, c.noCrosshair);
    c.painted = c.getDrawPosition ? source::FindQuickInfo(*g_client, c.getDrawPosition, c.noPainted)
                                  : source::FindPaintedCrosshair(*g_client, c.noPainted);
    if (!c.getDrawPosition && c.painted.paints.empty()) {
        c.weaponPaint = source::FindWeaponCrosshairPaint(*g_client, c.noWeaponDrawn);
        if (c.weaponPaint) {
            try {
                const char* surfaceName = nullptr;
                c.surface = source::VguiSurface(surfaceName);
                c.surfaceDraws = source::FindSurfaceDraws(SurfaceImage(), SurfaceMethods(c.surface), c.noWeaponDrawn);
                if (c.surfaceDraws.filledRect < 0) {
                    c.noWeaponDrawn = std::string("the weapon draws the crosshair on ") + surfaceName +
                                      ", whose draws are not where looked: " + c.noWeaponDrawn;
                    c.weaponPaint = 0;
                }
            } catch (const std::exception& e) {
                c.noWeaponDrawn = std::string("the weapon draws the crosshair on vgui's surface, and ") + e.what();
                c.weaponPaint = 0;
            }
        }
    }
#ifndef _WIN64
    if (!c.Any()) c.targeted = source::FindTargetedCrosshair(*g_client, c.noTargeted);
#else
    c.noTargeted = "CTargeted's crosshair is looked for in the x86 build alone";
#endif
    if (!c.Any())
        log::Line(wanted ? "crosshair: not found: %s; %s; %s; %s" : "crosshair: stays centred: %s; %s; %s; %s", c.noCrosshair.c_str(), c.noPainted.c_str(), c.noWeaponDrawn.c_str(),
                  c.noTargeted.c_str());
    else if (c.painted.paints.empty()) log::Line("crosshair: the quick info around it stays centred: %s", c.noPainted.c_str());
    if (!c.painted.missed.empty()) log::Line("crosshair: %s", c.painted.missed.c_str());
    return c;
}

// Reported on only once its hooks are in. One the profile names ([game] crosshair =
// "backend: ...") that does not go in is reported as failed.
void InstallCrosshairs(const Crosshairs& c, bool wanted, bool marker, double reticleCm) {
    const auto missing = [wanted](const std::string& why) {
        if (wanted) hold::Missing("crosshair", why);
        else feature::Off("crosshair", why);
    };
    if (!c.Any()) {
        missing(c.noCrosshair + "; " + c.noPainted + "; " + c.noWeaponDrawn + "; " + c.noTargeted);
        return;
    }
    try {
        if (!g_trace->Usable()) throw std::runtime_error("the crosshair is placed by a trace, and " + g_trace->Unusable());
        // The backend's own mark: its surface is found before any crosshair hook goes in.
        void* markSurface = nullptr;
        source::SurfaceFill markDraws;
        if (marker) {
            if (c.painted.paints.empty())
                throw std::runtime_error("the profile asks for a mark of the backend's own ([reticle] marker), which is drawn from the "
                                         "HUD panels' Paint, and none was found");
            const char* surfaceName = nullptr;
            markSurface = source::VguiSurface(surfaceName);
            std::string noDraws;
            markDraws = source::FindSurfaceFill(SurfaceImage(), SurfaceMethods(markSurface), noDraws);
            if (markDraws.filledRect < 0) throw std::runtime_error(std::string("the mark is drawn on ") + surfaceName + ", and " + noDraws);
        }
        if (c.getDrawPosition) source::InstallCrosshair(c.getDrawPosition, *g_client, *g_trace, reticleCm);
        if (!c.painted.paints.empty()) source::InstallPaintedCrosshair(c.painted, *g_client, *g_trace, reticleCm);
        if (marker) source::InstallPaintMarker(c.painted, markSurface, markDraws, SurfaceImage());
        if (c.weaponPaint)
            source::InstallSurfaceCrosshair(c.weaponPaint, c.surfaceDraws, c.surface, SurfaceImage(), *g_client, *g_trace, reticleCm);
        if (c.targeted.paint) source::InstallTargetedCrosshair(c.targeted, *g_client, *g_trace, reticleCm, wanted);
        source::CrosshairsLive();
        hold::Installed("crosshair");
    } catch (const std::exception& e) {
        if (!wanted) log::Line("crosshair: stays centred: %s", e.what());
        missing(e.what());
    }
}

// The lights the player carries that were found, and why the others were not.
struct Lights {
    source::Flashlight stock;
    source::Va deferred = 0;  // Black Mesa: a deferred light of its own, placed from the local player's eye
    source::Va held = 0;      // INFRA: the player's own light, beside the stock CFlashlightEffect
    std::string why;

    bool Any() const { return !stock.updateLights.empty() || deferred || held; }
};

Lights FindLights() {
    Lights l;
    l.stock = source::FindFlashlight(*g_client, l.why);
    if (l.stock.updateLights.empty()) {
        std::string noDeferred;
        l.deferred = source::FindDeferredFlashlight(*g_client, noDeferred);
        if (l.deferred && !g_entities) {
            noDeferred = "the deferred light needs the local player's entity, and the client's entities could not be read";
            l.deferred = 0;
        }
        if (!l.deferred) l.why += "; " + noDeferred;
    }
    std::string noHeld;
    l.held = source::FindHeldFlashlight(*g_client, noHeld);
    if (!l.held) l.why += "; " + noHeld;
    if (!l.Any()) log::Line("flashlight: not followed: %s", l.why.c_str());
    return l;
}

void InstallStockFlashlight(const source::Flashlight& light, double multiplier) {
    // Read before UpdateLight is detoured: its first bytes are then a jump to ours.
    std::string noShadow;
    const source::FlashlightShadow shadow = source::FindFlashlightShadow(*g_client, light.updateLights, noShadow);
    source::InstallFlashlight(light, *g_client, *g_engineClient, multiplier);
    if (shadow.holder) {
        try {
            source::InstallFlashlightShadow(shadow, *g_client);
        } catch (const std::exception& e) {
            noShadow = e.what();
        }
    }
    if (!noShadow.empty())
        log::Line("flashlight: a turned light stays set back along its own beam, so its shadows can show from the eye: %s",
                  noShadow.c_str());
}

// Reported on only once its hooks are in, as the crosshair is.
void InstallLights(const Lights& l, double multiplier) {
    if (!l.Any()) {
        feature::Off("light-follow", l.why);
        return;
    }
    try {
        if (!l.stock.updateLights.empty()) InstallStockFlashlight(l.stock, multiplier);
        if (l.deferred) source::InstallDeferredFlashlight(l.deferred, *g_client, *g_engineClient, *g_entities, multiplier);
#ifndef _WIN64
        if (l.held) source::InstallHeldFlashlight(l.held, *g_client, multiplier);
#endif
        source::FlashlightsLive();
        feature::On("light-follow");
    } catch (const std::exception& e) {
        log::Line("flashlight: not followed: %s", e.what());
        feature::Off("light-follow", e.what());
    }
}

void* RenderView() {
    const char* name = nullptr;
    return source::Interface(L"engine.dll", {"VEngineRenderView014", "VEngineRenderView013", "VEngineRenderView012", "VEngineRenderView008"}, name);
}

// The renderer's Push3DView, which the held weapon's pass goes through;
// holder 0 with the reason in `why`.
source::RendererPush FindWeaponPush(std::string& why) {
    try {
        return source::FindPush3DView(*g_engine, g_engine->Methods(*static_cast<const source::Va*>(RenderView()), 80), why);
    } catch (const std::exception& e) {
        why = e.what();
        return {};
    }
}

// Whether the weapon pass's detour went in. One the profile names ([game] weapon =
// "backend: ...") that does not go in is reported as failed.
bool HookWeaponView(const source::RendererPush& push, const std::string& noWeaponView, bool declared) {
    const auto missing = [declared](const std::string& why) {
        if (declared) hold::Missing("weapon-view", why);
        else feature::Off("weapon-view", why);
    };
    if (!push.holder) {
        missing(noWeaponView);
        return false;
    }
    try {
        source::InstallWeaponView(push, *g_engine, declared);
        hold::Installed("weapon-view");
        return true;
    } catch (const std::exception& e) {
        missing(e.what());
        return false;
    }
}

// The carry stands in for the pass the Push3DView detour finds, so it goes in only beside it.
void HookViewModelCarry(const source::ViewModelCarry& carry, bool weaponViewIn, std::string noCarry) {
    if (!weaponViewIn) {
        noCarry = "the weapon pass it stands in for was not found" + (noCarry.empty() ? std::string() : "; " + noCarry);
    } else if (carry.calcViewModelView) {
        try {
            source::InstallViewModelCarry(carry, *g_client);
        } catch (const std::exception& e) {
            noCarry = e.what();
        }
    }
    if (!noCarry.empty()) log::Line("weapon: the view model is not carried: %s", noCarry.c_str());
}

std::optional<source::PushShape> ShapeOfPush(const source::RendererPush& push) {
    try {
        if (push.holder) return source::ShapeOfPush(push, *g_engine);
    } catch (const std::exception& e) {
        log::Line("3d: %s", e.what());
    }
    return std::nullopt;
}

// Nothing, with why nobody can stand inside the game, where a lens could not be given all that it sees.
std::optional<source::ListCalls> FindListCalls(const source::RendererPush& push, const std::optional<source::PushShape>& shape, std::string& notInside) {
    if (!notInside.empty()) return std::nullopt;
    try {
        if (!shape) throw std::runtime_error("the renderer's Push3DView was not found or not read");
        return source::FindListCalls(push, *shape, *g_engine);
    } catch (const std::exception& e) {
        notInside = source::kPartsMissing + std::string(e.what());
        return std::nullopt;
    }
}

// Where the view model is not carried it is not known here either, and all of it is drawn.
void LeaveOutMissingTextures() {
    try {
        if (!g_entities) throw std::runtime_error("the client's entities could not be read");
        const source::Image materials(reinterpret_cast<std::uintptr_t>(WaitForModule(L"materialsystem.dll")));
        std::string why;
        std::optional<source::ModelMaterials> found = source::FindModelMaterials(*g_engine, materials, why);
        if (!found) throw std::runtime_error(why);
        void* const models = source::Interface(L"engine.dll", "VModelInfoClient006");
        const auto parts = std::make_shared<source::NoMissingTextures>(models, g_entities->BaseEntityShort("m_nModelIndex"), std::move(*found));
        source::ForEachViewModel([parts](const void* viewModel, bool inside) { parts->Placed(viewModel, inside); });
    } catch (const std::exception& e) {
        log::Line("vr: what of a held weapon has no picture is drawn in the headset as the game draws it: %s", e.what());
    }
}

// The surface keeps letters until it is told to draw them. Portal's crosshair is one, and its arcs are pictures.
void TakeReticleInside(source::Eyes& eyes) {
    std::function<void()> drawLetters = [] {};
    try {
        const char* name = nullptr;
        void* const surface = source::VguiSurface(name);
        const std::vector<source::Va> methods = SurfaceMethods(surface);
        std::string why;
        const int slot = source::FindTextFlush(SurfaceImage(), methods, why);
        if (slot < 0) throw std::runtime_error(why);
        const auto flush = reinterpret_cast<void(__thiscall*)(void*)>(static_cast<std::uintptr_t>(methods[static_cast<std::size_t>(slot)]));
        drawLetters = [flush, surface] { flush(surface); };
        log::Line("vr: the game's reticle goes round the aim mark in the headset, its letters by ISurface::DrawFlushText (slot %d)", slot);
    } catch (const std::exception& e) {
        log::Line("vr: what of the game's reticle is letters may stay on the HUD in the headset: %s", e.what());
    }
    source::InsideReticle([&eyes, drawLetters](bool begins) {
        drawLetters();
        return eyes.Reticle(begins);
    });
}

// 3D and VR are extras on top of tracking, as collision is: a game without what they take goes on flat.
void InstallEyes(const std::string& notDeep, const std::string& notInside, std::optional<source::ListCalls> lists,
                 const source::PaintedCrosshair::Paint& hudPaint, bool reticleInside) {
    // A game that is not drawn in 3D can still have the player inside it, unless it says otherwise.
    std::string why = notInside.empty() ? std::string{} : notDeep;
    const auto found = [&]() -> std::optional<source::EyesFound> {
        source::EyesFound f;
        const auto fields = source::FindEyeFields(*g_engine, why);
        if (!fields) return std::nullopt;
        f.fields = *fields;
        f.connection = source::FindConnection(*g_engine, g_engine->Methods(g_engineClient->Vtable(), source::kEngineClientSlots), g_engineClient->IsInGameAt(), why);
        if (!f.connection.channelVtable) return std::nullopt;
        const char* name = nullptr;
        f.materials = source::Interface(L"materialsystem.dll", {"VMaterialSystem081", "VMaterialSystem080"}, name);
        const source::Image materials(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"materialsystem.dll")));
        f.context = source::FindGetRenderContext(materials, materials.Methods(*static_cast<const source::Va*>(f.materials), 256), why);
        if (f.context.slot < 0) return std::nullopt;
        f.queue = source::FindCallQueue(materials, why);
        if (f.queue.slot < 0) return std::nullopt;
        void* const vgui = source::Interface(L"engine.dll", "VEngineVGui001");
        const int slot = source::FindVguiPaint(*g_engine, g_engine->Methods(*static_cast<const source::Va*>(RenderView()), 80), reinterpret_cast<source::Va>(vgui), why);
        if (slot < 0) return std::nullopt;
        f.vguiPaint = g_engine->Methods(*static_cast<const source::Va*>(vgui), 64).at(static_cast<std::size_t>(slot));
        log::Line("3d: the edges of a view at +0x%x to +0x%x of CViewSetup, its shape at +0x%x; %s GetRenderContext in slot %d, GetCallQueue in slot %d; the "
                  "engine's vgui Paint at RVA 0x%x",
                  f.fields.top, f.fields.right, f.fields.aspect, name, f.context.slot, f.queue.slot, Rva(*g_engine, f.vguiPaint));
        return f;
    };
    try {
        if (why.empty())
            if (auto f = found()) {
                f->lists = std::move(lists);
                std::string noBlur;
                f->blur = source::FindMotionBlur(*g_client, noBlur);
                if (f->blur) log::Line("3d: the game's motion blur at client RVA 0x%x is to be left out while both eyes are drawn", Rva(*g_client, f->blur));
                else log::Line("3d: the game's motion blur stays on where it is, for the left eye alone: %s", noBlur.c_str());
                std::string noEdges;
                f->edges = source::FindEdgeBlur(*g_client, noEdges);
                if (f->edges.bind) log::Line("vr: the game's blurred edges, set at client RVA 0x%x, are to be drawn as the middle is in a headset", Rva(*g_client, f->edges.bind));
                else if (!noEdges.empty()) log::Line("vr: %s%s", source::kEdgesBlurred, noEdges.c_str());
                std::string noMarks;
                f->drawnThisFrame = source::FindDrawnThisFrame(*g_client, noMarks);
                if (!f->drawnThisFrame.empty())
                    log::Line("3d: the glow asks at client RVA 0x%x and 0x%x who was drawn this frame, which is asked again for each view after the first",
                              Rva(*g_client, f->drawnThisFrame[0]), Rva(*g_client, f->drawnThisFrame[1]));
                else if (!noMarks.empty()) log::Line("3d: %s%s", source::kGlowFilled, noMarks.c_str());
                std::string noPicture;
                f->zoomPicture = hudPaint.vtable ? source::FindZoomPicture(*g_client, hudPaint.method, hudPaint.vtable, noPicture) : 0;
                if (f->zoomPicture) log::Line("vr: what a zoom lays over the screen, at client RVA 0x%x, is to be left out in the headset", Rva(*g_client, f->zoomPicture));
                else log::Line("vr: nothing that a zoom lays over the screen is left out in the headset: %s", hudPaint.vtable ? noPicture.c_str() : "no HUD panel's Paint is known");
                source::Eyes& eyes = source::InstallEyes(*f, notInside);
                if (reticleInside) TakeReticleInside(eyes);
                LeaveOutMissingTextures();
                if (notDeep.empty()) feature::On("stereo");
                else feature::Off("stereo", notDeep);
                return;
            }
    } catch (const std::exception& e) {
        why = e.what();
    }
    feature::Off("stereo", why);
}

}  // namespace

void RunBackend(HMODULE self) {
    const std::wstring dir = cameraunlock::os::SelfModuleDirectory(self);

    const HMODULE client = WaitForModule(L"client.dll");
    const HMODULE engine = WaitForModule(L"engine.dll");
    const std::string mod = source::ModOfClient(cameraunlock::os::ModuleFilePath(client));
    source::Profile gameProfile = source::Load(dir + L"\\profiles", mod);
    log::Line("game: the %s mod; profile %s%s%s", mod.c_str(), gameProfile.source.c_str(), gameProfile.name.empty() ? "" : ", ",
              gameProfile.name.c_str());
    const Config config = config::Load(dir, uht::profile::Defaults(gameProfile));
    const bool aiming = gameProfile.ads.has_value();
    const bool marker = gameProfile.marker;
    const double reticleCm = gameProfile.reticle.distanceCm;
    const std::string notDeep = gameProfile.stereo.off;
    std::string notInside = gameProfile.vr.off;

    g_client.emplace(reinterpret_cast<std::uintptr_t>(client));
    g_engine.emplace(reinterpret_cast<std::uintptr_t>(engine));
    const auto t0 = std::chrono::steady_clock::now();
    const source::RenderBoundary boundary = source::FindRenderBoundary(*g_client);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    log::Line("discovery: complete in %lld ms", static_cast<long long>(ms));
    for (const std::string& line : source::Describe(boundary, *g_client)) log::Line("  %s", line.c_str());
    // The 2004 branch's IEngineVGui has no IsGameUIVisible; a profile for it turns the gate off.
    if (gameProfile.gameUiGate) g_vgui.emplace(*g_engine);
    g_engineClient.emplace(*g_engine);
    log::Line("engine: %s, IsInGame in slot %d, GetMaxClients at RVA 0x%x, GetLocalPlayer at RVA 0x%x", g_engineClient->Interface(),
              g_engineClient->IsInGameSlot(), Rva(*g_engine, g_engineClient->GetMaxClientsAt()), Rva(*g_engine, g_engineClient->GetLocalPlayerAt()));
    FollowSplitScreen(config);

    const ProfilePaths paths = PathsOf(gameProfile);
    if (!paths.onEntities.empty()) OpenEntitiesFor(gameProfile, paths.onEntities);
    // Not worth the head tracking of a player on the flat screen.
    for (const std::string& gone : source::DropUnknownGlass(gameProfile.vr, [](const std::string& name) { return g_entities && g_entities->Names(name); }))
        log::Line("vr: %s: %s names what no table of any client class has, so the glass does not come up for it", gameProfile.source.c_str(), gone.c_str());
    if (gameProfile.ads) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(gameProfile, "no profile says when the sights are up"));
    const source::GameRules rules = paths.rules ? FindGameRules(gameProfile) : source::GameRules{};
    g_trace.emplace(*g_engine);
    log::Line("trace: %s TraceRay at RVA 0x%x, Ray_t flags at +0x%x; lean collision %s", g_trace->Interface(),
              Rva(*g_engine, g_trace->TraceRay()), g_trace->RayFlags(), gameProfile.collision.enabled ? "on" : "off");
    if (g_trace->Usable())
        log::Line("trace: trace_t fraction at +0x%x, startsolid at +0x%x", g_trace->TraceFraction(), g_trace->TraceStartSolid());
    else
        log::Line(gameProfile.crosshair.rfind("backend:", 0) == 0
                      ? "trace: nothing is traced, so the lean goes through walls and the crosshair cannot be placed: %s"
                      : "trace: nothing is traced, so the lean goes through walls and the crosshair stays centred: %s",
                  g_trace->Unusable().c_str());
    if (g_trace->StaticProps().refHandleSlot >= 0)
        log::Line("trace: a static prop's handle (GetRefEHandle, slot %d) masked by 0x%x is 0x%x", g_trace->StaticProps().refHandleSlot,
                  g_trace->StaticProps().mask, g_trace->StaticProps().value);
    else
        log::Line("trace: static props are not hit by the lean or the crosshair, only the world (%s)", g_trace->NoStaticProps().c_str());
    // The crosshair's trace stops at the NPC, door or prop the shot hits, as the
    // mods' UTIL_TraceLine with MASK_SHOT did (trace_filter.h).
    try {
        if (!g_entities) OpenEntities();
        g_trace->HitEntities({g_entities->BaseEntityField("m_hOwnerEntity", true), g_entities->BaseEntityField("m_CollisionGroup", false)});
        log::Line("trace: entities keep m_hOwnerEntity at +0x%x and m_CollisionGroup at +0x%x; the crosshair's trace stops at them, "
                  "the lean %s",
                  g_trace->Fields().owner, g_trace->Fields().collisionGroup,
                  gameProfile.leanHitsEntities ? "too ([collision] entities)" : "at the world and static props only");
    } catch (const std::exception& e) {
        log::Line(gameProfile.leanHitsEntities
                      ? "trace: the crosshair's trace and the lean pass through entities, though the profile asks the lean to stop at "
                        "them ([collision] entities); only the world and static props stop them: %s"
                      : "trace: the crosshair's trace passes through entities to the world and static props behind them: %s",
                  e.what());
    }

    const Crosshairs crosshairs = FindCrosshairs(gameProfile.crosshair.rfind("backend:", 0) == 0);
    const Lights lights = FindLights();
    if (!g_trace->Usable()) feature::Off("lean-collision", "nothing can be traced: " + g_trace->Unusable());
    else if (gameProfile.collision.enabled) feature::On("lean-collision");
    else feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    // The held weapon is drawn with a FOV of its own; its pass gets its own view
    // so the weapon swings no further than the aim does when the head turns.
    std::string noWeaponView;
    const source::RendererPush push = FindWeaponPush(noWeaponView);
    // Once that pass is seen, the weapon entity is carried onto the drawn view
    // instead, and with it what is placed from it (RTX Remix's lights of the
    // portal gun's glows).
    std::string noCarry;
    const source::ViewModelCarry carry = source::FindViewModelCarry(*g_client, noCarry);

    if (gameProfile.cursorGate) {
        g_surface.emplace();
        log::Line("gates: the cursor, read through %s IsCursorVisible in slot %d", g_surface->Interface(), g_surface->CursorVisibleSlot());
        source::SetCursorGate(*g_surface);
    }
    log::Line("gates: game UI %s, cursor %s, out of a game on, %zu from the profile", gameProfile.gameUiGate ? "on" : "off",
              gameProfile.cursorGate ? "on" : "off", gameProfile.gates.size());
    const bool crosshairWanted = gameProfile.crosshair.rfind("backend:", 0) == 0;
    if (crosshairWanted) hold::Require("crosshair");
    const bool weaponDeclared = gameProfile.weapon.rfind("backend:", 0) == 0;
    if (weaponDeclared) hold::Require("weapon-view");
    g_trackers = std::make_unique<view::Trackers>(config, g_split ? view::Trackers::kMaxPlayers : 1);
    source::Install(boundary, *g_client, g_vgui ? &*g_vgui : nullptr, *g_engineClient, g_split ? &*g_split : nullptr, g_entities ? &*g_entities : nullptr,
                    rules, *g_trace, *g_trackers, config, std::move(gameProfile));

    InstallCrosshairs(crosshairs, crosshairWanted, marker, reticleCm);
    InstallLights(lights, config.light.multiplier);
    // Before the weapon's hook, as the renderer's Push3DView is read for it.
    const std::optional<source::PushShape> pushShape = ShapeOfPush(push);
    const bool weaponViewIn = HookWeaponView(push, noWeaponView, weaponDeclared);
    HookViewModelCarry(carry, weaponViewIn, noCarry);
#ifdef UHT_DEV_INPUT
    dev::StartIsolatedInputIfAsked(dir);
    if (g_trace) source::LogShotsIfAsked(dir, *g_trace);
#endif
    hotkeys::Register(config, *g_trackers, aiming);
    log::Line("backend: running, tracking %s", config.enable_on_startup ? "on" : "off until the toggle key");
    // After everything a player with 3D and VR off has, as it takes up to a second.
    std::optional<source::ListCalls> lists = FindListCalls(push, pushShape, notInside);
    InstallEyes(notDeep, notInside, std::move(lists), crosshairs.painted.panel,
                std::ranges::any_of(crosshairs.painted.paints, [](const source::PaintedCrosshair::Paint& p) { return p.what == "CHudPortalCrosshair::Paint"; }));
}

}  // namespace uht
