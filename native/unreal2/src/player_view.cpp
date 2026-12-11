// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "player_view.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#ifdef UHT_DEV_INPUT
#include "dev_console.h"
#endif
#include "feature_log.h"
#include "follow.h"
#include "frame.h"
#include "gates.h"
#include "head_turn.h"
#include "lean_trace.h"
#include "pose_applier.h"
#include "scene_frame.h"
#include "session.h"
#include "worn.h"

namespace uht::ue2::player_view {
namespace {

namespace log = cameraunlock::logging;

// The weapon pass is checked against the posed view, so a lasting miss holds the pose and is
// let go after a wait to be checked again.
hold::Retry g_weaponRetry("weapon-view");
#ifdef UHT_DEV_INPUT
bool g_devWeaponTurn = true, g_devWorn = true;
// Where the next posed scene node goes, empty for nowhere.
std::wstring g_devNodeFile;
#endif

using SceneNode = void*(__fastcall*)(void*, void*, void*, void*, std::uintptr_t, FVector, FRotator, float, float);
using CameraSceneNode = void*(__fastcall*)(void*, void*, void*, std::uintptr_t, FVector, FRotator, float);
using MasterFrame = void*(__fastcall*)(void*, void*, std::uintptr_t, FVector, FRotator, void*);

// How far the weapon's camera may sit from the player's clean view and still
// be taken for it: the same view built again by PlayerCalcView, give or take
// a shake (units; 65536ths of a turn, 2 degrees).
constexpr double kWeaponEyeSlack = 16.0;
constexpr int kWeaponTurnSlack = 364;
// A camera whose FOV is this close to its controller's FovAngle is the player's view (degrees).
constexpr float kPlayerFovSlack = 0.5f;
// A change of the zoom base worth a log line (degrees).
constexpr double kZoomBaseLogged = 0.05;
constexpr double kHalfDegToRad = 3.14159265358979323846 / 360.0;
// How many bytes of a two-FOV scene node its matrices are looked for in:
// BioshockHD.exe's matrix update reads the node up to +0x3f8 (its rotator at
// +0x3e4, FOVs at +0x3f0 and +0x3f4).
constexpr std::size_t kSceneNodeBytes = 0x500;
#ifdef UHT_DEV_INPUT
constexpr std::size_t kDevNodeBytes = 0x700;
#endif

struct State {
    std::unique_ptr<view::PoseApplier> applier;
    void* original = nullptr;

    // Unreal Engine 1's frame is made from the viewport alone: its Actor, and that actor's FovAngle.
    std::uintptr_t viewportClass = 0, fovClass = 0;
    std::optional<Property> viewportActor, fovAngle;
    bool otherCameraLogged = false;
    bool framedViewLogged = false;
    double loggedZoomBase = -1;

    // Stock Unreal Engine 2 draws the held weapon (Canvas.DrawActor from the
    // weapon's RenderOverlays) through an FCameraSceneNode of its own, at the
    // weapon's DisplayFOV, from the player's clean view. This frame's posed
    // player view, for that camera to take the head too.
    struct WeaponView {
        bool live = false;
        std::uintptr_t controller = 0;
        PosedView view;
    } weaponView;
    bool weaponViewLogged = false, weaponMissLogged = false;
    // Why the last two-FOV scene node's world and weapon matrices were not read, empty when they were.
    std::string worldWhy = "unread", weaponWhy = "unread";
    // The world's tangents over the view FOV's, as last logged.
    double loggedTanRatio = 0;
};
State g;

void SetZoomBase(float drawn) {
    const Path& path = *session::GameProfile().zoom.base;
    std::string why;
    const std::optional<Value> v = session::Read(path, why);
    const double base = v && v->Number() > 0 ? v->Number() : 0;
    g.applier->SetZoomBase(base);
    if (std::abs(base - g.loggedZoomBase) > kZoomBaseLogged) {
        g.loggedZoomBase = base;
        if (base > 0) log::Line("zoom: %s gives a base of %.1f degrees; the view is drawn at %.1f", path.text.c_str(), base, drawn);
        else log::Line("zoom: %s does not read (%s); the reference is the FOV drawn at longest", path.text.c_str(), why.c_str());
    }
}

// The pose on this frame's eye; false leaves the game's own. `headTurned` is
// set when the frame reached the player's head.
bool PoseView(std::uintptr_t actor, FVector& loc, FRotator& rot, float fov, bool& headTurned) {
    reticle::Rest();
    g.weaponView.live = false;
    follow::Rest();
    if (session::Failed() || !actor) return false;
    try {
        const std::uintptr_t controller = session::ControllerOf(actor);
        if (!controller) return false;
        bool forgot = false;
        const bool player = session::TakeController(controller, forgot);
        if (forgot) worn::Forget();
        if (!player) return false;
#ifdef UHT_DEV_INPUT
        dev_console::Run(controller);
#endif
        if (session::TakeLevel()) {
            reticle::LevelChanged();
            worn::Forget();
            head_turn::LevelChanged();
        }
        const Profile& profile = session::GameProfile();
        if (profile.zoom.base) SetZoomBase(fov);
        std::function<bool()> aiming;
        if (profile.ads) aiming = [] { return session::AnyTruthy(session::GameProfile().ads->aiming); };
        Vec3 location = ToShared(loc, profile.cmPerUnit);
        Rot rotation = ToShared(rot);
        const FRotator clean = rot;
        const FVector cleanEye = loc;
        view::LeanQuery lean;
        if (profile.collision.enabled) {
            if (const std::uintptr_t pawn = session::PawnOf(controller)) lean = lean_trace::From(pawn);
        }
        g.applier->Compute(controller, location, rotation, fov, gates::HeldBy, lean, aiming);
        loc = FromShared(location, profile.cmPerUnit);
        rot = FromShared(rotation, clean);
        const PosedView view{cleanEye, loc, clean, rot, fov};
        g.weaponView = {true, controller, view};
        if (!profile.follows.empty()) follow::Track(clean, rot);
        if (profile.reticle) reticle::Place(view);
#ifdef UHT_DEV_INPUT
        if (!profile.worn.empty() && g_devWorn) worn::Place(view);
#else
        if (!profile.worn.empty()) worn::Place(view);
#endif
        headTurned = head_turn::Turn(controller, clean, rot);
        return true;
    } catch (const std::exception& e) {
        session::Fail("view", e.what());
        return false;
    }
}

// A frame that is not posed, or posed without reaching the head, hands the
// head back to the game.
bool Pose(std::uintptr_t actor, FVector& loc, FRotator& rot, float fov) {
    bool headTurned = false;
    const bool posed = PoseView(actor, loc, rot, fov, headTurned);
    if (!headTurned) head_turn::HandBack(actor);
    return posed;
}

#ifdef UHT_DEV_INPUT
// The view, both FOVs and the node's bytes, for a look at where a game keeps its matrices.
void DumpNode(const std::uint8_t* node, const PosedView& v, float fov, float weaponFov) {
    const std::wstring file = std::exchange(g_devNodeFile, {});
    std::array<std::uint8_t, kDevNodeBytes> bytes;
    if (!ReadBytes(reinterpret_cast<std::uintptr_t>(node), bytes.data(), bytes.size())) {
        log::Line("dev: the scene node does not read");
        return;
    }
    FILE* f = _wfopen(file.c_str(), L"wb");
    if (!f) throw std::runtime_error("dev: could not write the scene node's file");
    std::fwrite(&v, sizeof(v), 1, f);
    std::fwrite(&fov, sizeof(fov), 1, f);
    std::fwrite(&weaponFov, sizeof(weaponFov), 1, f);
    std::fwrite(bytes.data(), bytes.size(), 1, f);
    std::fclose(f);
    log::Line("dev: the scene node at 0x%x is written out", static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(node)));
}
#endif

// The posed frame's scene node, just built from the drawn view: the world's
// projection in it places a flash crosshair, and the held weapon's pass, drawn
// at weaponFov from the same view, is turned to put the clean aim where the
// world's projection puts it.
void AfterSceneNode(std::uint8_t* node, float fov, float weaponFov) {
    const PosedView& v = g.weaponView.view;
    std::array<std::uint8_t, kSceneNodeBytes> bytes;
    scene::Found found;
    if (ReadBytes(reinterpret_cast<std::uintptr_t>(node), bytes.data(), bytes.size()))
        found = scene::Find(bytes.data(), bytes.size(), v.eye, v.drawn, fov, weaponFov, session::GameProfile().weaponApart);
    else
        found.worldWhy = found.weaponWhy = "the scene node's first " + std::to_string(kSceneNodeBytes) + " bytes do not read";
    if (found.worldWhy != g.worldWhy) {
        g.worldWhy = found.worldWhy;
        if (found.worldWhy.empty()) log::Line("view: the world's projection is read from the scene node");
        else {
            std::string held;
            for (const scene::Tangents& t : found.projections) {
                char one[48];
                std::snprintf(one, sizeof(one), "%s%.4f by %.4f", held.empty() ? "" : ", ", t.x, t.y);
                held += one;
            }
            log::Line("view: the world's projection is not read from the scene node, so the crosshair stays where the game puts it: %s (half-field "
                      "tangents in the node: %s; the weapon's FOV %.1f)",
                      found.worldWhy.c_str(), held.empty() ? "none" : held.c_str(), weaponFov);
        }
    }
    if (found.world) {
        const double viewTan = std::tan(fov * 3.14159265358979323846 / 360.0), ratio = found.world->x / viewTan;
        if (std::abs(ratio - g.loggedTanRatio) > 0.01 * ratio) {
            g.loggedTanRatio = ratio;
            log::Line("view: the scene node draws the world at half-field tangents %.4f across and %.4f down; the view's FOV of %.1f gives %.4f "
                      "across, %.3f times smaller",
                      found.world->x, found.world->y, fov, viewTan, ratio);
        }
    }
    if (found.weaponWhy != g.weaponWhy) {
        g.weaponWhy = found.weaponWhy;
        if (found.weaponWhy.empty())
            log::Line("weapon: the held weapon is drawn at %.1f degrees against the view's %.1f, through its projection at +0x%x in the scene "
                      "node, %s; it is turned so the aim lands where the world puts it",
                      weaponFov, fov, static_cast<unsigned>(*found.weaponProjection),
                      found.weaponViewProjection ? "with a view-projection of its own" : "with no view-projection of its own");
        else log::Line("weapon: the held weapon's pass is drawn as the game made it: %s", found.weaponWhy.c_str());
    }
    const std::optional<Reticle>& reticle = session::GameProfile().reticle;
    if (reticle && reticle->flash) {
        if (found.world) reticle::PlaceFlash(v, *found.world);
        else {
            reticle::PutBackFlash();
            hold::HoldBriefly("crosshair", "the world's projection is not read from the scene node: " + found.worldWhy);
        }
    }
#ifdef UHT_DEV_INPUT
    if (!g_devNodeFile.empty()) DumpNode(node, v, fov, weaponFov);
#endif
    const bool turned = !(v.cleanEye == v.eye && v.clean == v.drawn);
    // Only a profile whose [game] weapon names this backend has its gun's pass turned.
    const bool backendGun = session::GameProfile().weapon.rfind("backend:", 0) == 0;
    g_weaponRetry.Tick();
    if (turned && found.weaponOwnFov && backendGun) {
        if (found.weaponProjection) g_weaponRetry.Worked();
        else g_weaponRetry.Failed(found.weaponWhy);
    }
    bool turnPass = backendGun && found.world && found.weaponProjection && turned;
#ifdef UHT_DEV_INPUT
    turnPass = turnPass && g_devWeaponTurn;
#endif
    std::optional<scene::WeaponPass> pass;
    if (turnPass) {
        pass = scene::TurnWeapon(*found.world, scene::ReadMat(bytes.data() + *found.weaponProjection),
                                 found.weaponView, v.cleanEye, v.clean, v.eye, v.drawn);
        scene::WriteMat(pass->projection, node + *found.weaponProjection);
        if (found.weaponViewProjection) scene::WriteMat(pass->viewProjection, node + *found.weaponViewProjection);
    }
#ifdef UHT_DEV_INPUT
    if (!g_devWorn) return;
#endif
    worn::PlaceInWeaponPass(v, pass ? &pass->keep : nullptr);
}

void* __fastcall OnSceneNode(void* self, void* edx, void* viewport, void* target, std::uintptr_t actor, FVector loc, FRotator rot, float fov,
                             float weaponFov) {
    const bool posed = Pose(actor, loc, rot, fov);
    void* node = reinterpret_cast<SceneNode>(g.original)(self, edx, viewport, target, actor, loc, rot, fov, weaponFov);
    if (posed && !session::Failed()) {
        try {
            AfterSceneNode(static_cast<std::uint8_t*>(self), fov, weaponFov);
        } catch (const std::exception& e) {
            session::Fail("view", e.what());
        }
    }
    return node;
}

float FovAngleOf(std::uintptr_t actor) {
    const Reflection& r = session::Refl();
    if (const std::uintptr_t cls = r.Class(actor); cls != g.fovClass) {
        g.fovClass = cls;
        g.fovAngle = r.FindProperty(cls, "FovAngle");
        if (!g.fovAngle) throw std::runtime_error(r.ClassName(actor) + " has no FovAngle");
    }
    return Or0<float>(actor + g.fovAngle->offset);
}

// The held weapon's camera (WeaponView) takes this frame's head pose: moved
// with the eye and turned so the weapon, placed on the clean aim, lands where
// the world's projection puts the aim (and the crosshair) despite its narrower
// FOV. Only a camera on the player's clean view is the weapon's; any other is
// left as the game made it, and false is returned.
bool PoseWeaponCamera(std::uintptr_t controller, FVector& loc, FRotator& rot, float fov) {
    const State::WeaponView& w = g.weaponView;
    const PosedView& v = w.view;
    if (!w.live || !controller || controller != w.controller || !(fov > 1.0f) || !(fov < 179.0f)) return false;
    const double dx = double(loc.x) - v.cleanEye.x, dy = double(loc.y) - v.cleanEye.y, dz = double(loc.z) - v.cleanEye.z;
    const double off = std::sqrt(dx * dx + dy * dy + dz * dz);
    const auto turn = [](std::int32_t a, std::int32_t b) { return std::abs(Wrapped(a - b)); };
    const int dp = turn(rot.pitch, v.clean.pitch), dyaw = turn(rot.yaw, v.clean.yaw), dr = turn(rot.roll, v.clean.roll);
    if (off > kWeaponEyeSlack || dp > kWeaponTurnSlack || dyaw > kWeaponTurnSlack || dr > kWeaponTurnSlack) {
        if (!g.weaponMissLogged) {
            g.weaponMissLogged = true;
            log::Line("weapon: a camera at %.1f degrees for the player is %.1f units and (%d, %d, %d) off the player's clean view, so it is "
                      "not taken for the held weapon's and is drawn as the game made it",
                      fov, off, dp, dyaw, dr);
        }
        return false;
    }
    const double ratio = std::tan(v.fov * kHalfDegToRad) / std::tan(fov * kHalfDegToRad);
    // Turned with the head first, keeping its small offset from the view; then
    // lined up on the player's clean aim, where the crosshair is put.
    rot = WeaponPass(v.clean, Carry(rot, v.clean, v.drawn, 1.0), ratio);
    loc = {loc.x + (v.eye.x - v.cleanEye.x), loc.y + (v.eye.y - v.cleanEye.y), loc.z + (v.eye.z - v.cleanEye.z)};
    if (!g.weaponViewLogged) {
        g.weaponViewLogged = true;
        log::Line("weapon: the held weapon is drawn through a camera of its own at %.1f degrees against the view's %.1f, %.1f units and "
                  "(%d, %d, %d) from the player's clean view; it takes the head pose, turned so the aim lands where the world puts it",
                  fov, v.fov, off, dp, dyaw, dr);
    }
    return true;
}

// Each frame POSTAL 2 builds the player's view and, for the held weapon,
// a second camera for the pawn at the weapon's FOV; the player's view is the
// one at the controller's FovAngle.
void* __fastcall OnCameraSceneNode(void* self, void* edx, void* viewport, std::uintptr_t actor, FVector loc, FRotator rot, float fov) {
    if (!session::Failed() && actor) {
        try {
            const std::uintptr_t controller = session::ControllerOf(actor);
            const float playerFov = controller ? FovAngleOf(controller) : fov;
            if (std::abs(fov - playerFov) < kPlayerFovSlack) {
                Pose(actor, loc, rot, fov);
            } else if (!PoseWeaponCamera(controller, loc, rot, fov) && !g.otherCameraLogged) {
                g.otherCameraLogged = true;
                log::Line("view: a camera at %.1f degrees is drawn for %s too; only the one at its controller's FovAngle (%.1f) is posed", fov,
                          session::Refl().Name(actor).c_str(), playerFov);
            }
        } catch (const std::exception& e) {
            session::Fail("view", e.what());
        }
    }
    return reinterpret_cast<CameraSceneNode>(g.original)(self, edx, viewport, actor, loc, rot, fov);
}

// The viewport's Actor, and that actor's FovAngle into `fov`.
std::uintptr_t ViewportActor(std::uintptr_t viewport, float& fov) {
    const Reflection& r = session::Refl();
    if (const std::uintptr_t cls = r.Class(viewport); cls != g.viewportClass) {
        g.viewportClass = cls;
        g.viewportActor = r.FindProperty(cls, "Actor");
        if (!g.viewportActor) throw std::runtime_error(r.ClassName(viewport) + ", the viewport a frame is made for, has no Actor");
    }
    const std::uintptr_t actor = session::ObjectAt(viewport, g.viewportActor);
    if (!actor) return 0;
    fov = FovAngleOf(actor);
    return actor;
}

// The player's view is the frame made with no bounds (UGameEngine::Draw passes
// none). A window that draws a view of its own into a part of the screen gives
// its bounds (Extension's XViewportWindow::Draw: Deus Ex's spy drone and
// targeting views, security camera screens) and is drawn as the game made it,
// leaving the crosshair and the light the player's frame set up.
void* __fastcall OnMasterFrame(void* self, void* edx, std::uintptr_t viewport, FVector loc, FRotator rot, void* bounds) {
    if (bounds) {
        if (!g.framedViewLogged) {
            g.framedViewLogged = true;
            log::Line("view: a frame with bounds of its own (a window's view, not the player's) is drawn too; it keeps the game's view");
        }
    } else if (!session::Failed() && viewport) {
        try {
            float fov = 0;
            if (const std::uintptr_t actor = ViewportActor(viewport, fov)) Pose(actor, loc, rot, fov);
        } catch (const std::exception& e) {
            session::Fail("view", e.what());
        }
    }
    return reinterpret_cast<MasterFrame>(g.original)(self, edx, viewport, loc, rot, bounds);
}

void* DetourFor(Entry::Kind kind) {
    switch (kind) {
        case Entry::Kind::SceneNode: return reinterpret_cast<void*>(&OnSceneNode);
        case Entry::Kind::CameraSceneNode: return reinterpret_cast<void*>(&OnCameraSceneNode);
        case Entry::Kind::MasterFrame: return reinterpret_cast<void*>(&OnMasterFrame);
    }
    throw std::logic_error("an entry kind with no detour");
}

// One line a feature for Headstart to read back (feature_log.h).
void LogFeatures(const Profile& profile) {
    if (profile.head) feature::On("head");
    else feature::Off("head", "no profile names the player's head bone");
    if (profile.reticle) feature::On("crosshair");
    else feature::Off("crosshair", "no profile names the game's crosshair window, so it stays where the game draws it");
    if (!profile.follows.empty()) feature::On("light-follow");
    else feature::Off("light-follow", "no profile names a light that turns with the head");
    if (profile.collision.enabled) feature::On("lean-collision");
    else feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    if (profile.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (profile.ads) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(profile, "no profile says when the sights are up"));
}

}  // namespace

Entry FromConstructors(const std::vector<Constructor>& constructors, const char* type) {
    std::vector<Constructor> eyes;
    for (const Constructor& c : constructors)
        if (c.pops == kPlayerSceneNodePops) eyes.push_back(c);
    if (eyes.size() != 1)
        throw std::runtime_error(std::to_string(eyes.size()) + " " + type +
                                 " constructors pop the 0x2c bytes of a viewport, target, view actor, eye, rotation and two FOVs, not one");
    return {Entry::Kind::SceneNode, eyes[0].entry, std::string(type) + " constructor"};
}

void Install(const Reflection& refl, const Entry& entry, std::uint32_t slot, view::Trackers& trackers, Profile profile, double lightMultiplier,
             const reticle::Hooks& reticleHooks) {
    session::Start(refl, std::move(profile), slot);
    const Profile& game = session::GameProfile();
    if (game.reticle && game.reticle->flash && entry.kind != Entry::Kind::SceneNode)
        throw std::runtime_error("[reticle] flash_clip is placed from a two-FOV scene node, and this game's view goes into the " + entry.what);
    for (const Profile::Worn& w : game.worn)
        if (w.weaponPass && entry.kind != Entry::Kind::SceneNode)
            throw std::runtime_error("[[worn]] " + w.actor.text + " has pass = \"weapon\", placed from a two-FOV scene node, and this game's view goes into the " +
                                     entry.what);
    follow::Start(lightMultiplier);
    reticle::Start(reticleHooks);
    g.applier = std::make_unique<view::PoseApplier>(trackers.Of(0));
    g.applier->SetHorizonLean(game.position.horizon);
    g.applier->SetZoomCompensation(game.zoom.enabled);
    if (game.worldSpaceYaw) view::PinWorldSpaceYaw(*game.worldSpaceYaw);
    log::Line("gates: paused %s, view target %s, %zu from the profile", game.pausedGate ? "on" : "off", game.viewTargetGate ? "on" : "off",
              game.gates.size());

    cameraunlock::hooks::InitializeHooksOrThrow();
    // Before the view: a posed frame places the crosshair through the hooks
    // this puts in (the window's ConfigureChild trampoline).
    reticle::Install();
    cameraunlock::hooks::InstallHookOrThrow(entry.at, DetourFor(entry.kind), &g.original, ("the " + entry.what).c_str());
    log::Line("view: the pose goes into the %s at 0x%x", entry.what.c_str(), static_cast<unsigned>(entry.at));
    LogFeatures(game);
}

#ifdef UHT_DEV_INPUT
void DevWeaponTurn(bool on) { g_devWeaponTurn = on; }
void DevWorn(bool on) { g_devWorn = on; }
void DevDumpNode(const std::wstring& file) { g_devNodeFile = file; }
#endif

}  // namespace uht::ue2::player_view
