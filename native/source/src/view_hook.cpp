// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "eyes.h"
#include "feature_log.h"
#include "game_fov.h"
#include "method.h"
#include "paths.h"
#include "pose_applier.h"
#include "two_eyes.h"
#include "view_setup.h"
#include "vr/standing.h"
#include "vr/vr_glass.h"

namespace uht::source {
namespace {

namespace log = cameraunlock::logging;

// One local player's view: its pose and the last frame it was put into.
struct Player {
    std::optional<view::PoseApplier> applier;
    std::optional<view::FovOverride> fov;
    PlayerView view;
    double loggedZoomBase = -1;
    int width = 0, height = 0;  // the rect the view was last drawn in
};

struct State {
    const EngineVGui* vgui = nullptr;  // set when the profile's game UI gate is on
    const Surface* surface = nullptr;  // set when the profile's cursor gate is on
    const EngineClient* engine = nullptr;
    const SplitScreen* split = nullptr;
    Entities* entities = nullptr;
    GameRules rules;
    std::string entitiesBroken;
    EngineTrace* trace = nullptr;
    view::Trackers* trackers = nullptr;
    Profile profile;
    std::array<Player, view::Trackers::kMaxPlayers> players;
    ViewCalibration calibration;
    std::optional<ViewFields> fields;
    bool failed = false;
    bool loggedOutOfRange = false;
    unsigned views = 0;  // posed so far, each FrameViews' serial
    Eyes* eyes = nullptr;
    std::optional<TwoEyes> frames;
};
State g;

const std::optional<FrameViews> kNoFrame;

using RenderView3 = void(__fastcall*)(UHT_THIS_TYPES, std::uint8_t*, int, int);
using RenderView4 = void(__fastcall*)(UHT_THIS_TYPES, std::uint8_t*, void*, int, int);
RenderView3 g_original3 = nullptr;
RenderView4 g_original4 = nullptr;

// The slot whose view or HUD the client is drawing now.
int ActiveSlot() { return g.split ? g.split->Active() : 0; }
bool InRange(int slot) { return slot >= 0 && slot < view::Trackers::kMaxPlayers; }
// The entity index of the local player in `slot`.
int LocalOf(int slot) { return g.split ? g.split->PlayerEntity(slot) : g.engine->GetLocalPlayer(); }

// The view of an InRange `slot`.
Player& At(int slot) { return g.players[static_cast<std::size_t>(slot)]; }

// The pose is off for this session: no view is posed from now on, and nothing
// that follows the last posed view (the crosshair, the light, the weapon) is
// left on it.
void PoseOff() {
    g.failed = true;
    for (Player& p : g.players) p.view.last.reset();
}

// The slot's view, its tracker opened on its first frame (player one's is
// opened at load).
Player& PlayerIn(int slot) {
    Player& p = At(slot);
    if (!p.applier) {
        p.applier.emplace(g.trackers->Of(slot));
        p.applier->SetZoomCompensation(g.profile.zoom.enabled);
        p.applier->SetHorizonLean(g.profile.position.horizon);
        if (g.split) p.applier->SetLogLabel("player " + std::to_string(slot + 1));
        p.fov.emplace(g.split ? "player " + std::to_string(slot + 1) + "'s view" : std::string("the view"), g.profile.keepGameFov);
        if (slot > 0)
            log::Line("player %d: split screen; this view (entity %d) has its own tracker, pose and gates", slot + 1, LocalOf(slot));
    }
    return p;
}

// `path` for the local player at entity index `local`.
Reading Read(const Path& path, int local, std::uint8_t** byte = nullptr) {
    if (path.root == "engine") return {static_cast<double>(g.engine->GetMaxClients())};
    // Parse lets through no other rules. path, and the backend found this one before Install.
    if (path.root == "rules") return {g.rules.playerControlledZombies() ? 1.0 : 0.0};
    if (!g.entitiesBroken.empty()) return {std::nullopt, false, g.entitiesBroken};
    try {
        return g.entities->Read(path, local, byte);
    } catch (const std::exception& e) {
        // Thrown into the game's render call it would end the game.
        g.entitiesBroken = std::string("entity reads are off: ") + e.what();
        log::Line("entities: %s; every path but engine.max_clients reads as unreadable from now on", e.what());
        return {std::nullopt, false, g.entitiesBroken};
    }
}

std::string HeldBy(const ReadPath& read) {
    if (g.vgui && g.vgui->IsGameUIVisible()) return "the game UI is up";
    if (g.surface && g.surface->IsCursorVisible()) return "the cursor is up";
    return source::HeldBy(g.profile, g.engine->IsInGame(), read);
}

// The zoom's base is a FOV setting read off the player, widened as the game
// widens it before the view is drawn. 0 where it does not read.
double ZoomBase(const ReadPath& read, int width, int height) {
    if (!g.engine->IsInGame() || width <= 0 || height <= 0) return 0;
    const Reading r = read(*g.profile.zoom.base);
    return r.value && *r.value > 0 ? WidenedFov(*r.value, width, height) : 0;
}

void SetZoomBase(Player& p, const char* who, const ReadPath& read, int width, int height, float drawn) {
    const double base = ZoomBase(read, width, height);
    p.applier->SetZoomBase(base);
    p.fov->SetBase(base);
    if (std::fabs(base - p.loggedZoomBase) > 0.05) {
        p.loggedZoomBase = base;
        if (base > 0)
            log::Line("%szoom: %s gives a base of %.1f degrees at %dx%d; the view is drawn at %.1f", who, g.profile.zoom.base->text.c_str(),
                      base, width, height, drawn);
        else log::Line("%szoom: %s does not read; the reference is the FOV drawn at longest", who, g.profile.zoom.base->text.c_str());
    }
}

// The held weapon carried onto the drawn view. CalcViewModelView poses the view
// model from the clean eye, and drawn from the turned view through its own,
// narrower FOV it would swing further than the world. Turning the weapon's
// pass (Push3DView below) puts the weapon right, but RTX Remix places the
// lights it makes of the weapon's glows from the main camera, so those stay
// behind (portal-with-rtx-headtracking src/camera_hook.cpp, "The weapon":
// about 70 px at a 15 degree head turn). Moving the entity instead, by the
// rigid move taking the weapon pass's camera onto the drawn one, draws it in
// the same place with the pass left on the main camera, and everything placed
// from its attachments (muzzle flashes, glows, Remix's lights) goes with it.
// It is moved as CalcViewModelView poses it, where the game moves it each
// frame. Moved later, in RenderView, the move was not drawn until the bones
// were set up again, and doing that there left the portal gun with no barrel
// flare in a Portal with RTX run. The head's pose for this frame is not worked
// out yet then, so the last view's pose, as it stood to that view's clean
// eye, is laid on this eye: in a fast head turn the weapon is a frame behind.
// The carry waits for a weapon pass seen
// drawn from the posed view at the view model's FOV (TurnWeaponPass), so it
// only runs where the pass it stands in for was found.
bool g_weaponSeen = false;
bool g_weaponDeclared = false;
ViewModelCarry g_carry;
using CalcViewModelView = void(__fastcall*)(UHT_THIS_TYPES, void*, const float*, const float*);
using SetVector = void(__fastcall*)(UHT_THIS_TYPES, const float*);
CalcViewModelView g_calcOriginal = nullptr;
bool g_loggedCarry = false;
std::function<void(const void*, bool)> g_forViewModel;
std::atomic<bool> g_forViewModels{false};  // g_forViewModel is there

void __fastcall CalcDetour(UHT_THIS, void* owner, const float* eyePosition, const float* eyeAngles) {
    g_calcOriginal(UHT_PASS, owner, eyePosition, eyeAngles);
    const int slot = ActiveSlot();
    if (!InRange(slot)) return;
    Player& p = At(slot);
    p.view.carried = false;
    if (g_forViewModels.load(std::memory_order_acquire)) g_forViewModel(self, p.view.last && p.view.last->inside);
    if (!g_weaponSeen || !p.view.last) return;
    const FrameViews& f = *p.view.last;
    if (!HasOwnWeaponFov(f)) return;
    float o[3], a[3];
    const auto* const vm = static_cast<const std::uint8_t*>(self);
    std::memcpy(o, vm + g_carry.originField, sizeof(o));
    std::memcpy(a, vm + g_carry.anglesField, sizeof(a));
    Vec3 origin{o[0], o[1], o[2]};
    Rot angles{a[0], a[1], a[2]};
    CarryViewModel(f, {eyePosition[0], eyePosition[1], eyePosition[2]}, {eyeAngles[0], eyeAngles[1], eyeAngles[2]}, origin, angles);
    o[0] = static_cast<float>(origin.x), o[1] = static_cast<float>(origin.y), o[2] = static_cast<float>(origin.z);
    a[0] = static_cast<float>(angles.pitch), a[1] = static_cast<float>(angles.yaw), a[2] = static_cast<float>(angles.roll);
    reinterpret_cast<SetVector>(g_carry.setLocalOrigin)(UHT_ON(self), o);
    reinterpret_cast<SetVector>(g_carry.setLocalAngles)(UHT_ON(self), a);
    p.view.carried = true;
    if (!g_loggedCarry) {
        g_loggedCarry = true;
        log::Line("weapon: the view model is carried onto the drawn view (weapon FOV %.1f against the world's %.1f), so its pass stays on "
                  "the main camera",
                  f.fovViewmodel, f.fov);
    }
}

// What the weapon's pass has changed, kept to put back.
using SavedPlace = std::array<std::uint8_t, ViewFields::kThroughAngles - 8>;  // origin and angles

// Whether the camera's place in CViewSetup is known: false while the run is
// still being found in the frames handed over, `setup` among them, or for
// good once it could not be.
bool FieldsFound(const std::uint8_t* setup) {
    if (g.fields) return true;
    try {
        if (!Readable(setup, kViewScan)) return false;
        g.fields = g.calibration.Feed(setup, kViewScan);
    } catch (const std::exception& e) {
        log::Line("view: %s; the pose is off for this session", e.what());
        PoseOff();
        return false;
    }
    if (!g.fields) return false;
    log::Line("view: CViewSetup holds width at +0x%x, height at +0x%x, fov at +0x%x, origin at +0x%x, angles at +0x%x",
              g.fields->width, g.fields->height, g.fields->fov, g.fields->Origin(), g.fields->Angles());
    return true;
}

// The view of split-screen slot `slot`, or null: for a slot past the
// trackers', or for good once its tracker could not be opened.
Player* TrackedPlayer(int slot) {
    if (!InRange(slot)) {
        if (!g.loggedOutOfRange) {
            g.loggedOutOfRange = true;
            log::Line("view: the client draws split-screen slot %d, past the %d local players with a tracker; that view is drawn clean", slot,
                      view::Trackers::kMaxPlayers);
        }
        return nullptr;
    }
    try {
        return &PlayerIn(slot);
    } catch (const std::exception& e) {
        log::Line("player %d: no tracker: %s; the pose is off for this session", slot + 1, e.what());
        PoseOff();
        return nullptr;
    }
}

// The lean's collision query for a view whose near clip plane is `zNear`
// inches off; empty when the profile turns lean collision off or nothing can
// be traced.
view::LeanQuery LeanCollision(float zNear) {
    if (!g.profile.collision.enabled || !g.trace->Usable()) return {};
    // The box must stand further off a wall than the near clip plane, or the wall is cut open.
    const double radius = std::max(g.profile.collision.radiusCm, zNear * kInchToCm * 1.25);
    if (radius != g.trace->LeanRadius()) {
        g.trace->SetLeanRadius(radius);
        log::Line("collision: the lean stops %.1f cm off walls (near clip plane %.1f cm)", radius, zNear * kInchToCm);
    }
    return {&EngineTrace::LeanQuery, g.trace};
}

bool InPlay(const std::string& held) { return held.empty() && !view::StoppedForAntiCheat(); }
headset::FlatFor g_flatFor;

EntityPass PassOf(int local) {
    // Entity 0 is the world; players are 1 and up.
    return g.trace->HitsEntities() && local > 0 && g.engine->IsInGame() ? g.trace->PassOf(g.entities->EntityAt(local)) : EntityPass{};
}

// Puts the pose of the player whose view this is into this call's view and
// keeps the clean origin and angles in `saved`; false while the run is still
// being found, or for good once it could not be (an exception thrown into the
// game's render call would end the game).
bool Apply(std::uint8_t* setup, SavedView& saved) {
    if (g.failed || !FieldsFound(setup)) return false;
    const int slot = ActiveSlot();
    Player* const tracked = TrackedPlayer(slot);
    if (!tracked) return false;
    Player& p = *tracked;
    const int local = LocalOf(slot);
    const ReadPath read = [local](const Path& path) { return Read(path, local); };
    char who[16] = "";
    if (g.split) std::snprintf(who, sizeof(who), "player %d: ", slot + 1);

    std::memcpy(saved.data(), setup + g.fields->fov, saved.size());
    const SourceView clean = ReadView(setup, *g.fields);
    Vec3 location = ToNeutral(clean.origin);
    Rot rotation = ToNeutral(clean.angles);
    const view::LeanQuery query = LeanCollision(clean.zNear);
    const EntityPass pass = PassOf(local);
    g.trace->SetLeanPass(g.profile.leanHitsEntities ? pass : EntityPass{});
    int size[2];
    std::memcpy(&size[0], setup + g.fields->width, 4);
    std::memcpy(&size[1], setup + g.fields->height, 4);
    if (size[0] > 0 && size[1] > 0 && (size[0] != p.width || size[1] != p.height)) {
        // A view that changes shape (split screen starting or ending) is drawn at another FOV,
        // and the time counted at the old one would outweigh it for minutes.
        if (p.width > 0) {
            p.applier->ResetZoomReference();
            p.fov->ResetReference();
            if (!g.profile.zoom.base)
                log::Line("%szoom: the view is now %dx%d, was %dx%d; the FOV drawn at longest is counted again", who, size[0], size[1],
                          p.width, p.height);
        }
        p.width = size[0];
        p.height = size[1];
    }
    if (g.profile.zoom.base) SetZoomBase(p, who, read, size[0], size[1], clean.fov);
    std::function<bool()> aiming;
    if (g.profile.ads) aiming = [&read] { return AnyTruthy(g.profile.ads->aiming, read); };
    // Read once a frame, for the pose and for GameFov's reference.
    std::optional<std::string> held;
    const auto heldBy = [&held, &read, slot] {
        if (held) return *held;
        held = HeldBy(read);
        // With VR up a flat frame is shown in the headset, which has the head already.
        if (slot == 0 && g.eyes && g.eyes->HeadsetUp()) {
            const bool plays = InPlay(*held), lasts = g_flatFor.Tell(plays, GetTickCount64());
            if (plays) held = lasts ? headset::kInsideFlat : headset::kInside;
        }
        return *held;
    };
    p.applier->Compute(reinterpret_cast<std::uintptr_t>(setup), location, rotation, clean.fov, heldBy, query, aiming);
    const Vec3 posedOrigin = ToSource(location);
    const Rot posedAngles = ToSource(rotation);
    WriteView(setup, *g.fields, posedOrigin, posedAngles);
    float fovViewmodel = 0;
    std::memcpy(&fovViewmodel, setup + g.fields->FovViewmodel(), sizeof(fovViewmodel));
    // GameFov: CViewSetup's fov is horizontal, already widened for the rect, so the
    // player's vertical degrees convert at the rect's own aspect. The viewmodel's FOV
    // (the next field) is left, as the game's own FOV setting leaves it.
    float drawn = clean.fov;
    if (size[0] > 0 && size[1] > 0) {
        // A frame a gate holds (a menu, a load, a scripted camera) is kept out of the un-zoomed reference too: its camera is not the play camera.
        const bool up = (aiming && aiming()) || !heldBy().empty();
        drawn = static_cast<float>(
            p.fov->Draw(clean.fov, up, ::cameraunlock::camera::FovAxis::Horizontal, static_cast<double>(size[0]) / size[1]));
        if (drawn != clean.fov) std::memcpy(setup + g.fields->fov, &drawn, sizeof drawn);
    }
    p.view.last = FrameViews{clean.origin, clean.angles, posedOrigin, posedAngles, drawn, size[0], size[1], fovViewmodel, ++g.views, pass};
    return true;
}

double NowMs() { return static_cast<double>(view::SteadyNowUs()) / 1000; }

// How far along the clean aim of `f` what it meets within `reach` inches is, or its end there.
double ShotOf(const FrameViews& f, double reach) {
    const Vec3 way = Forward(f.cleanAngles), from = f.cleanOrigin;
    const auto point = [&](double t) { return Vec3{from.x + way.x * t, from.y + way.y * t, from.z + way.z * t}; };
    double along = reach;
    if (g.trace->Usable())
        if (const EngineTrace::Hit hit = g.trace->Sweep(from, point(reach), 0, EngineTrace::kShotMask, f.pass); !hit.startSolid) along = reach * hit.fraction;
    return along;
}

struct OffWalls {
    cameraunlock::camera::LeanClamp clamp;
    Vec3 from;
    double atMs = 0;
} g_standingLean, g_standingRise;

// How far the head may be from the clean eye, out of the walls. An eye is off to the side of the head's middle, so
// it is held that much further off them.
cameraunlock::unreal::FVector OutOfWalls(OffWalls& hold, double skinCm, const Vec3& from, const cameraunlock::unreal::FVector& lean, float zNear,
                                         const EntityPass& pass) {
    // As PoseApplier's: a camera cut or a gap brings no walls along.
    constexpr double kCutCm = 100, kCutMs = 250, kMostMs = 100;
    const double now = NowMs(), gap = now - std::exchange(hold.atMs, now);
    const Vec3 had = std::exchange(hold.from, from);
    if (gap > kCutMs || std::hypot(from.x - had.x, from.y - had.y, from.z - had.z) > kCutCm) hold.clamp.Reset();
    const view::LeanQuery query = LeanCollision(zNear);
    if (!query.query || !view::CollisionEnabled()) return lean;
    const double radius = g.trace->LeanRadius();
    g.trace->SetLeanRadius(radius + headset::kEyeAsideCm * g.profile.vr.scale);
    g.trace->SetLeanPass(g.profile.leanHitsEntities ? pass : EntityPass{});
    hold.clamp.SetSettings({static_cast<float>(skinCm), view::CollisionReleaseSmoothing()});
    const cameraunlock::math::Vec3 allowed =
        hold.clamp.Apply({static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)},
                         {static_cast<float>(lean.X), static_cast<float>(lean.Y), static_cast<float>(lean.Z)},
                         static_cast<float>(std::min(gap, kMostMs) / 1000), query.query, query.context);
    g.trace->SetLeanRadius(radius);
    return {allowed.x, allowed.y, allowed.z};
}

// The game as TwoEyes draws it.
class Played final : public TwoEyes::Game {
public:
    int Slot() const override { return ActiveSlot(); }
    PlayerView* ViewOf(int slot) override { return InRange(slot) ? &At(slot).view : nullptr; }
    bool Alone() const override { return !g.split || !g.split->IsValid(1); }
    const ViewFields* Fields() const override { return g.fields && !g.failed ? &*g.fields : nullptr; }
    bool Pose(std::uint8_t* setup, SavedView& saved) override { return Apply(setup, saved); }
    bool Plays() override {
        if (!TrackedPlayer(0)) return false;
        const int local = LocalOf(0);
        return InPlay(HeldBy([local](const Path& path) { return Read(path, local); }));
    }
    double Magnifies(const SourceView& clean, int width, int height) override {
        const int local = LocalOf(0);
        const ReadPath read = [local](const Path& path) { return Read(path, local); };
        const bool through = LooksThrough(g.profile.vr, read);
        const double times = zoom_.Update(clean.fov, through, g.profile.ads && AnyTruthy(g.profile.ads->aiming, read), source::NowMs(),
                                          g.profile.zoom.base ? ZoomBase(read, width, height) : 0, g.profile.vr.glassLeast, g.profile.vr.glassFrom);
        const bool shown = times > 1;
        if (shown) mostTimes_ = std::max(mostTimes_, times);
        if (shown != std::exchange(shown_, shown)) {
            if (shown) log::Line("vr: the player looks through a scope: the game's view is %.1f degrees, and %.1f without the zoom", clean.fov, zoom_.Unzoomed());
            else log::Line("vr: the scope is down, after magnifying %.1f times at most", std::exchange(mostTimes_, 1.0));
        }
        return times;
    }
    std::uint8_t* OwnScope() override {
        if (!g.profile.vr.ownScope) return nullptr;
        std::uint8_t* flag = nullptr;
        const Reading r = Read(*g.profile.vr.ownScope, LocalOf(0), &flag);
        if (r.value && !flag && !std::exchange(saidWide_, true))
            log::Line("vr: the game's own scope stays in the headset: %s is not kept in one byte", g.profile.vr.ownScope->text.c_str());
        return flag && *flag ? flag : nullptr;
    }
    cameraunlock::unreal::FVector Lean(const Vec3& from, const cameraunlock::unreal::FVector& lean, float zNear) override {
        return OutOfWalls(g_standingLean, 0, from, lean, zNear, PassOf(LocalOf(0)));
    }
    cameraunlock::unreal::FVector Rise(const Vec3& from, const cameraunlock::unreal::FVector& rise, float zNear) override {
        return OutOfWalls(g_standingRise, headset::kRiseSkinCm * g.profile.vr.scale, from, rise, zNear, PassOf(LocalOf(0)));
    }
    void Stands(const pose::HeadPose& head) override {
        g_flatFor.Tell(false, 0);
        At(0).applier->Stand(head, headset::kInside);
    }
    FrameViews NewFrame() override {
        FrameViews f{};
        f.serial = ++g.views, f.pass = PassOf(LocalOf(0));
        return f;
    }
    double AimedAt(const FrameViews& frame, double reach) override { return ShotOf(frame, reach); }
    double NowMs() override { return source::NowMs(); }

private:
    vr::Zoom zoom_;
    bool shown_ = false;
    double mostTimes_ = 1;
    bool saidWide_ = false;
};
Played g_played;

#ifdef _WIN64
bool g_threeArguments = false;

void __fastcall DetourAny(UHT_THIS, std::uint8_t* setup, std::uintptr_t second, std::uintptr_t third, std::uintptr_t fourth) {
    const DrawArguments given{second, third, fourth, g_threeArguments};
    g.frames->DrawFrame(setup, given.What(), [&](std::uint8_t* view, int what) {
        const DrawArguments a = given.With(what);
        reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, std::uint8_t*, std::uintptr_t, std::uintptr_t, std::uintptr_t)>(g_original4)(UHT_PASS, view, a.second,
                                                                                                                                         a.third, a.fourth);
    });
}
#else
void __fastcall Detour3(UHT_THIS, std::uint8_t* setup, int clearFlags, int whatToDraw) {
    g.frames->DrawFrame(setup, whatToDraw, [&](std::uint8_t* view, int what) { g_original3(UHT_PASS, view, clearFlags, what); });
}

void __fastcall Detour4(UHT_THIS, std::uint8_t* setup, void* hudView, int clearFlags, int whatToDraw) {
    g.frames->DrawFrame(setup, whatToDraw, [&](std::uint8_t* view, int what) { g_original4(UHT_PASS, view, hudView, clearFlags, what); });
}
#endif

// The held weapon is drawn in a pass of its own: the renderer's Push3DView is
// handed this frame's posed view at the weapon's FOV. That pass is drawn from
// angles that put the aim where the world's projection puts it, and the
// caller's view is given back after.
void* g_push = nullptr;
bool g_loggedUncarried = false;

bool Close(double a, double b, double within) { return std::fabs(a - b) <= within; }

// Pushes at a weapon FOV of its own seen before any matched this frame's posed
// view; past kUnmatchedPushes the weapon-view feature is reported off.
int g_unmatchedPushes = 0;
constexpr int kUnmatchedPushes = 2000;

bool TurnWeaponPass(std::uint8_t* view, SavedPlace& saved) {
    if (!g.fields || !view) return false;
    const std::optional<FrameViews>& f = LastFrame();
    if (!f || !HasOwnWeaponFov(*f)) return false;
    if (!Readable(view, g.fields->fov + ViewFields::kThroughZNear)) {  // all ReadView reads
        static bool logged = false;
        if (!logged) {
            logged = true;
            log::Line("weapon pass: Push3DView's view argument at 0x%p cannot be read as a CViewSetup, so the held weapon is drawn unturned",
                      static_cast<void*>(view));
        }
        return false;
    }
    const SourceView v = ReadView(view, *g.fields);
    if (!Close(v.fov, f->fovViewmodel, 0.01)) return false;
    const std::optional<EyeDrawn>& eye = g.frames->Eye();
    const Vec3& o = eye ? eye->origin : f->posedOrigin;
    const Rot& a = f->posedAngles;
    if (!Close(v.origin.x, o.x, 0.01) || !Close(v.origin.y, o.y, 0.01) || !Close(v.origin.z, o.z, 0.01) ||
        !Close(v.angles.pitch, a.pitch, 0.001) || !Close(v.angles.yaw, a.yaw, 0.001) || !Close(v.angles.roll, a.roll, 0.001)) {
        // A pass at the weapon's FOV not drawn from the posed view: past a few
        // thousand of those with none matched, the weapon pass is not where looked.
        if (!g_weaponSeen && g_unmatchedPushes >= 0 && ++g_unmatchedPushes > kUnmatchedPushes) {
            g_unmatchedPushes = -1;
            const std::string why = std::to_string(kUnmatchedPushes) + " views pushed at the weapon's FOV were none of them this "
                                    "frame's posed view, so the held weapon swings further than the aim when the head turns";
            if (g_weaponDeclared) hold::Missing("weapon-view", why);
            else feature::Off("weapon-view", why);
        }
        return false;
    }
    const Vec3 from = eye ? eye->weapon : v.origin;
    // The carried view model is drawn from the posed view as it is.
    if (At(ActiveSlot()).view.carried) {
        if (!eye) return false;
        std::memcpy(saved.data(), view + g.fields->Origin(), saved.size());
        WriteView(view, *g.fields, from, v.angles);
        return true;
    }
    const double ratio = FovTanRatio(f->fov, v.fov);
    std::memcpy(saved.data(), view + g.fields->Origin(), saved.size());
    WriteView(view, *g.fields, from, WeaponPassAngles(f->cleanAngles, f->posedAngles, ratio));
    if (g_loggedCarry && !g_loggedUncarried) {
        g_loggedUncarried = true;
        log::Line("weapon: a weapon pass was drawn with no view model carried; that pass is turned instead, and what is placed from the "
                  "weapon (its effects, RTX Remix's lights of them) is not moved with it");
    }
    if (!g_weaponSeen) {
        g_weaponSeen = true;
        if (g_unmatchedPushes < 0) hold::Installed("weapon-view");
        log::Line("weapon: the held weapon's pass is drawn at %.1f degrees against the world's %.1f; it is turned so the aim lands "
                  "where the world puts it", v.fov, f->fov);
    }
    return true;
}

template <std::size_t>
using Arg = std::uintptr_t;

// The renderer's Push3DView with its arguments after `this`, the view the K-th.
template <std::size_t K, class Indices>
struct Push;
template <std::size_t K, std::size_t... I>
struct Push<K, std::index_sequence<I...>> {
    static void __fastcall Detour(UHT_THIS, Arg<I>... args) {
        const std::uintptr_t all[] = {args...};
        auto* const view = reinterpret_cast<std::uint8_t*>(all[K]);
        const PushedForLens lens(*g.frames, view);
        SavedPlace saved;
        const bool turned = TurnWeaponPass(view, saved);
        reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, Arg<I>...)>(g_push)(UHT_PASS, args...);
        if (!turned) return;
        const std::size_t kept = g.frames->Eye() ? 0 : g.fields->Angles() - g.fields->Origin();
        std::memcpy(view + g.fields->Origin() + kept, saved.data() + kept, saved.size() - kept);
    }
};

template <std::size_t K, std::size_t... N>
void* PushDetourOf(std::size_t arguments, std::index_sequence<N...>) {
    void* detour = nullptr;
    ((arguments == N + 1 ? detour = reinterpret_cast<void*>(&Push<K, std::make_index_sequence<N + 1>>::Detour) : nullptr), ...);
    return detour;
}

// Push3DView takes 4 to 7 arguments in the branches seen; the view is one of the first two.
void* PushDetour(int arguments, int view) {
    if (arguments < 4 || arguments > 7) return nullptr;
    const auto n = static_cast<std::size_t>(arguments);
    if (view == 0) return PushDetourOf<0>(n, std::index_sequence<3, 4, 5, 6>{});
    if (view == 1) return PushDetourOf<1>(n, std::index_sequence<3, 4, 5, 6>{});
    return nullptr;
}

}  // namespace

const std::optional<FrameViews>& LastFrame() {
    const int slot = ActiveSlot();
    return InRange(slot) ? At(slot).view.last : kNoFrame;
}

void SetCursorGate(const Surface& surface) { g.surface = &surface; }

int ActiveSplitScreenSlot() { return ActiveSlot(); }

const std::optional<FrameViews>& LastFrameOfEntity(int entity) {
    if (!g.split) return entity == g.engine->GetLocalPlayer() ? g.players[0].view.last : kNoFrame;
    for (int slot = 0; slot < view::Trackers::kMaxPlayers; ++slot)
        if (g.split->IsValid(slot) && g.split->PlayerEntity(slot) == entity) return At(slot).view.last;
    return kNoFrame;
}

void Install(const RenderBoundary& boundary, const Image& client, const EngineVGui* vgui, const EngineClient& engine,
             const SplitScreen* split, Entities* entities, GameRules rules, EngineTrace& trace, view::Trackers& trackers,
             const Config& config, Profile profile) {
    g.vgui = vgui;
    g.engine = &engine;
    g.split = split;
    g.entities = entities;
    g.rules = rules;
    g.trace = &trace;
    g.trackers = &trackers;
    g.profile = std::move(profile);
    PlayerIn(0);
    g.frames.emplace(g_played, TwoEyes::Scale{g.profile.reticle.distanceCm, 100 * g.profile.vr.scale, g.profile.vr.glassCross});
    view::SetTrackingEnabled(config.enable_on_startup);
    view::SetWorldSpaceYaw(config.world_space_yaw);
    if (g.profile.worldSpaceYaw) view::PinWorldSpaceYaw(*g.profile.worldSpaceYaw);

    cameraunlock::hooks::InitializeHooksOrThrow();
    const bool three = boundary.arguments == 3;
#ifdef _WIN64
    g_threeArguments = three;
    void* detour = reinterpret_cast<void*>(&DetourAny);
    void** original = reinterpret_cast<void**>(&g_original4);
#else
    void* detour = three ? reinterpret_cast<void*>(&Detour3) : reinterpret_cast<void*>(&Detour4);
    void** original = three ? reinterpret_cast<void**>(&g_original3) : reinterpret_cast<void**>(&g_original4);
#endif
    cameraunlock::hooks::InstallHookOrThrow(boundary.renderView, detour, original, "CViewRender::RenderView");
    log::Line("view: detoured CViewRender::RenderView at RVA 0x%x (%d arguments)", static_cast<unsigned>(boundary.renderView - client.Base()),
              boundary.arguments);
}

void ForEachViewModel(std::function<void(const void* viewModel, bool inside)> does) {
    g_forViewModel = std::move(does);
    g_forViewModels.store(true, std::memory_order_release);
}

void InstallViewModelCarry(const ViewModelCarry& carry, const Image& client) {
    // CalcDetour reads g_carry, so it is set before the detour goes in.
    g_carry = carry;
    try {
        cameraunlock::hooks::InstallHookOrThrow(carry.calcViewModelView, &CalcDetour, &g_calcOriginal, "C_BaseViewModel::CalcViewModelView");
    } catch (...) {
        g_carry = {};
        throw;
    }
    const auto rva = [&client](Va va) { return static_cast<unsigned>(va - client.Base()); };
    log::Line("weapon: detoured C_BaseViewModel::CalcViewModelView at RVA 0x%x (slot %d); SetLocalOrigin 0x%x (+0x%x), SetLocalAngles "
              "0x%x (+0x%x); the view model is carried onto the drawn view",
              rva(carry.calcViewModelView), carry.calcSlot, rva(carry.setLocalOrigin), carry.originField, rva(carry.setLocalAngles),
              carry.anglesField);
}

namespace {

struct Renderer {
    void* self = nullptr;
    const Va* vtable = nullptr;
};
// The renderer IVRenderView hands its views to.
Renderer RendererOf(const RendererPush& push, const Image& engine) {
    void* const renderer = engine.Read<void*>(push.holder);
    if (!renderer) throw std::runtime_error("the renderer IVRenderView::Push3DView hands its views to is not made yet");
    if (push.offset % sizeof(Va) != 0 || push.offset >= 0x100 * sizeof(Va))
        throw std::runtime_error("IVRenderView::Push3DView calls the renderer's slot at +0x" + std::to_string(push.offset) +
                                 ", which is not a vtable slot");
    if (!Readable(renderer, sizeof(void*))) throw std::runtime_error("the renderer IVRenderView::Push3DView hands its views to does not read");
    const auto* const vtable = *static_cast<const Va* const*>(renderer);
    if (!Readable(vtable, push.offset + sizeof(Va))) throw std::runtime_error("the renderer's vtable does not read up to Push3DView");
    return {renderer, vtable};
}

}  // namespace

PushShape ShapeOfPush(const RendererPush& push, const Image& engine) {
    const Va target = RendererOf(push, engine).vtable[push.offset / sizeof(Va)];
    return {MethodArguments(engine, target, 0x4000), FindPushedView(engine, target)};
}

ListCalls FindListCalls(const RendererPush& push, const PushShape& shape, const Image& engine) {
    const Renderer renderer = RendererOf(push, engine);
    const std::size_t slot = push.offset / sizeof(Va);
    std::string why;
    ListCalls c;
    c.lists = FindWorldLists(engine, engine.Methods(reinterpret_cast<Va>(renderer.vtable), 64), slot, shape.arguments, why);
    if (!c.lists.build) throw std::runtime_error(why);
    if (c.lists.viewSize > TwoEyes::kMostView) throw std::runtime_error("the renderer's views are " + Hex(c.lists.viewSize) + " bytes long");
    c.push3d = renderer.vtable[slot];
    c.pushedView = shape.view;
    if (c.lists.pushArguments != 5 + c.pushedView || c.pushedView > 1)
        throw std::runtime_error("the renderer's Push3DView takes " + std::to_string(c.lists.pushArguments) + " arguments with the view argument " + std::to_string(c.pushedView + 1));
    log::Line("3d: what the world draws for a lens is listed by the whole view: the renderer's method at engine RVA 0x%x, with its views of 0x%x bytes",
              static_cast<unsigned>(c.lists.build - engine.Base()), c.lists.viewSize);
    return c;
}

void InstallWeaponView(const RendererPush& push, const Image& engine, bool declared) {
    g_weaponDeclared = declared;
    const Va target = RendererOf(push, engine).vtable[push.offset / sizeof(Va)];
    if (!engine.InCode(target)) throw std::runtime_error("the renderer's Push3DView is not in engine.dll's code");
    const int view = FindPushedView(engine, target);
#ifdef _WIN64
    // Every argument goes in a register or a stack slot of its own and the
    // callee pops nothing, so the detour hands on seven: those past the ones
    // Push3DView takes are the caller's frame, read and never used. Its own
    // count is only checked against the view's place.
    const int arguments = MethodArguments(engine, target, 0x4000);
    if (view >= arguments)
        throw std::runtime_error("the renderer's Push3DView reads " + std::to_string(arguments) + " arguments, and its view would be argument " +
                                 std::to_string(view + 1));
    void* detour = PushDetour(7, view);
#else
    const Walk w = WalkFunction(engine, target, 0x4000);
    if (w.returns.size() != 1) throw std::runtime_error("the renderer's Push3DView returns " + std::to_string(w.returns.size()) + " ways");
    const int arguments = *w.returns.begin() / 4;
    void* detour = PushDetour(arguments, view);
#endif
    if (!detour)
        throw std::runtime_error("the renderer's Push3DView takes " + std::to_string(arguments) + " arguments with the view argument " +
                                 std::to_string(view + 1) + ", not 4 to 7 with the view argument 1 or 2");
    cameraunlock::hooks::InstallHookOrThrow(target, detour, &g_push, "the renderer's Push3DView");
    log::Line("weapon: detoured the renderer's Push3DView at engine RVA 0x%x (%d arguments, the view argument %d); the held weapon's pass "
              "gets its own view",
              static_cast<unsigned>(target - engine.Base()), arguments, view + 1);
}

namespace {

HMODULE ThisModule() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&ThisModule), &self);
    return self;
}

}  // namespace

Eyes& InstallEyes(const EyesFound& found, const std::string& notInside) {
    g.eyes = new Eyes(found, g.profile.stereo.screenM * 100 / kInchToCm, g.profile.stereo.off, notInside, *g.frames,
                      stereo::SettingsFile(paths::ForModule(ThisModule())));
    g.frames->Show(g.eyes);
    std::thread([] {
        for (;;) {
            g.eyes->Look();
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }).detach();
    return *g.eyes;
}

}  // namespace uht::source
