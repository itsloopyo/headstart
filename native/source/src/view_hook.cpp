// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_hook.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "eyes.h"
#include "feature_log.h"
#include "game_fov.h"
#include "method.h"
#include "pose_applier.h"
#include "view_setup.h"
#include "vr/standing.h"

namespace uht::source {
namespace {

namespace log = cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

// One local player's view: its pose and the last frame it was put into.
struct Player {
    std::optional<view::PoseApplier> applier;
    std::optional<view::FovOverride> fov;
    std::optional<FrameViews> last;
    double loggedZoomBase = -1;
    bool carried = false;  // the view model was carried for the view being set up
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
    HeldSettings settings;
};
State g;

// The eye whose RenderView runs, for the views it hands the renderer.
struct EyeDrawn {
    bool inside = false;
    Vec3 origin;          // where the eye is
    Vec3 weapon;          // where the held weapon's pass is drawn from
    Part part;            // of a frame that is drawn for a lens, as the next two
    float fov = 0, aspect = 0;
};
std::optional<EyeDrawn> g_eye;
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
    for (Player& p : g.players) p.last.reset();
}

// Whether the held weapon's pass is drawn at a FOV of its own in frame `f`.
bool OwnWeaponFov(const FrameViews& f) {
    return f.fovViewmodel > 0 && f.fovViewmodel < 180 && std::fabs(f.fovViewmodel - f.fov) > 0.01;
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
Reading Read(const Path& path, int local) {
    if (path.root == "engine") return {static_cast<double>(g.engine->GetMaxClients())};
    // Parse lets through no other rules. path, and the backend found this one before Install.
    if (path.root == "rules") return {g.rules.playerControlledZombies() ? 1.0 : 0.0};
    if (!g.entitiesBroken.empty()) return {std::nullopt, false, g.entitiesBroken};
    try {
        return g.entities->Read(path, local);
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
// widens it before the view is drawn.
void SetZoomBase(Player& p, const char* who, const ReadPath& read, int width, int height, float drawn) {
    double base = 0;
    if (g.engine->IsInGame() && width > 0 && height > 0) {
        const Reading r = read(*g.profile.zoom.base);
        if (r.value && *r.value > 0) base = WidenedFov(*r.value, width, height);
    }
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

void __fastcall CalcDetour(UHT_THIS, void* owner, const float* eyePosition, const float* eyeAngles) {
    g_calcOriginal(UHT_PASS, owner, eyePosition, eyeAngles);
    const int slot = ActiveSlot();
    if (!InRange(slot)) return;
    Player& p = At(slot);
    p.carried = false;
    if (!g_weaponSeen || !p.last) return;
    const FrameViews& f = *p.last;
    if (!OwnWeaponFov(f)) return;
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
    p.carried = true;
    if (!g_loggedCarry) {
        g_loggedCarry = true;
        log::Line("weapon: the view model is carried onto the drawn view (weapon FOV %.1f against the world's %.1f), so its pass stays on "
                  "the main camera",
                  f.fovViewmodel, f.fov);
    }
}

// What a view's pose changes, kept to put back: fov, fovViewmodel, origin and angles.
using SavedView = std::array<std::uint8_t, ViewFields::kThroughAngles>;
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
        if (slot == 0 && g.eyes && g.eyes->Lenses().Up()) {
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
    p.last = FrameViews{clean.origin, clean.angles, posedOrigin, posedAngles, drawn, size[0], size[1], fovViewmodel, ++g.views, pass};
    return true;
}

// A view drawn spends its carry: a later view's pass with no CalcViewModelView
// before it is turned.
void Uncarry() {
    if (const int slot = ActiveSlot(); InRange(slot)) At(slot).carried = false;
}

void Restore(std::uint8_t* setup, const SavedView& saved) {
    std::memcpy(setup + g.fields->fov, saved.data(), saved.size());
}

double NowMs() { return static_cast<double>(view::SteadyNowUs()) / 1000; }

struct Shot {
    Vec3 at;
    double along = 0;  // inches
};
// What the clean aim of `f` meets within `reach` inches, or its end there.
Shot ShotOf(const FrameViews& f, double reach) {
    const Vec3 way = Forward(f.cleanAngles), from = f.cleanOrigin;
    const auto point = [&](double t) { return Vec3{from.x + way.x * t, from.y + way.y * t, from.z + way.z * t}; };
    double along = reach;
    if (g.trace->Usable())
        if (const EngineTrace::Hit hit = g.trace->Sweep(from, point(reach), 0, EngineTrace::kShotMask, f.pass); !hit.startSolid) along = reach * hit.fraction;
    return {point(along), along};
}

// The fields a frame drawn twice changes, given back after.
struct Kept {
    explicit Kept(std::uint8_t* at) : setup(at), size(std::max<std::size_t>(SpanOf(g.eyes->Fields()), g.fields->fov + ViewFields::kThroughAngles)) {
        std::memcpy(bytes.data(), setup, size);
    }
    ~Kept() { std::memcpy(setup, bytes.data(), size); }
    Kept(const Kept&) = delete;
    Kept& operator=(const Kept&) = delete;
    static constexpr std::size_t kMost = 0x200;
    std::array<std::uint8_t, kMost> bytes;
    std::uint8_t* const setup;
    const std::size_t size;
};

cu::FVector ToUnreal(const Vec3& v) { return {v.x, v.y, v.z}; }

cameraunlock::camera::LeanClamp g_standingLean;
Vec3 g_standingFrom;
double g_stoodAtMs = 0;
std::optional<cu::FQuat4d> g_vrBody;
vr::AimDepth g_vrDepth;

// How far the head may be from the clean eye, out of the walls. An eye is off to the side of the head's middle, so
// it is held that much further off them.
cu::FVector StandingLean(const Vec3& from, const cu::FVector& lean, float zNear, const EntityPass& pass) {
    // As PoseApplier's: a camera cut or a gap brings no walls along.
    constexpr double kCutCm = 100, kCutMs = 250, kMostMs = 100;
    const double now = NowMs(), gap = now - std::exchange(g_stoodAtMs, now);
    const Vec3 had = std::exchange(g_standingFrom, from);
    if (gap > kCutMs || std::hypot(from.x - had.x, from.y - had.y, from.z - had.z) > kCutCm) g_standingLean.Reset();
    const view::LeanQuery query = LeanCollision(zNear);
    if (!query.query || !view::CollisionEnabled()) return lean;
    const double radius = g.trace->LeanRadius();
    g.trace->SetLeanRadius(radius + headset::kEyeAsideCm * g.profile.vr.scale);
    g.trace->SetLeanPass(g.profile.leanHitsEntities ? pass : EntityPass{});
    g_standingLean.SetSettings({0.0f, view::CollisionReleaseSmoothing()});
    const cameraunlock::math::Vec3 allowed =
        g_standingLean.Apply({static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)},
                             {static_cast<float>(lean.X), static_cast<float>(lean.Y), static_cast<float>(lean.Z)},
                             static_cast<float>(std::min(gap, kMostMs) / 1000), query.query, query.context);
    g.trace->SetLeanRadius(radius);
    return {allowed.x, allowed.y, allowed.z};
}

// Draws the frame for the eyes of a player inside the game; false where it is to be drawn flat.
template <class Draw>
bool DrawInside(std::uint8_t* setup, int whatToDraw, const Draw& draw) {
    const vr::View* const lenses = g.eyes->Lenses().Now();
    Player* const player = lenses ? TrackedPlayer(0) : nullptr;
    if (!player) return false;
    const int local = LocalOf(0);
    const std::string held = HeldBy([local](const Path& path) { return Read(path, local); });
    if (!InPlay(held)) return false;

    const EyeFields& at = g.eyes->Fields();
    const Kept kept(setup);
    const HeldAt unblurred(g.settings.motionBlur, 0), open(g.settings.portalsOpen, 1);
    const SourceView clean = ReadView(setup, *g.fields);
    int size[2];
    std::memcpy(&size[0], setup + g.fields->width, 4);
    std::memcpy(&size[1], setup + g.fields->height, 4);
    const Vec3 from = ToNeutral(clean.origin);
    const Rot facing = ToNeutral(clean.angles);
    const cu::FRotator faces{facing.pitch, facing.yaw, facing.roll};
    const EntityPass pass = PassOf(local);
    const double cmPerMetre = 100 * g.profile.vr.scale;
    const cu::FQuat4d base = headset::Base(faces, vr::AimLimitsOf(*lenses), g_vrBody);
    g_vrBody = base;
    const headset::Place head =
        headset::Head(*lenses, base, ToUnreal(from), StandingLean(from, headset::Lean(*lenses, base, cmPerMetre), clean.zNear, pass));
    const std::array<headset::Place, 2> eyes{headset::EyeOf(*lenses, 0, head, cmPerMetre), headset::EyeOf(*lenses, 1, head, cmPerMetre)};
    const cu::FRotator turned = cu::QuatToRotator(head.turn);
    g_flatFor.Tell(false, 0);
    player->applier->Stand(headset::HeadOff(turned, faces), headset::kInside);

    const Symmetric all = Around(*lenses);
    const float fov = all.Fov(), aspect = all.Aspect();
    player->last = FrameViews{clean.origin, clean.angles, ToSource(Vec3{head.at.X, head.at.Y, head.at.Z}), ToSource(Rot{turned.Pitch, turned.Yaw, turned.Roll}),
                              fov, size[0], size[1], fov, ++g.views, pass, true};
    const double reach = vr::kFarAimMetres * cmPerMetre / kInchToCm;
    const Vec3 way = ToNeutral(Forward(clean.angles));
    const auto marks = headset::AimMarks(eyes, ToUnreal(from), {way.x / kInchToCm, way.y / kInchToCm, way.z / kInchToCm}, cmPerMetre,
                                         ShotOf(*player->last, reach).along * kInchToCm, g_vrDepth, NowMs());
    const int slot = g.eyes->Lenses().Draw();
    g.eyes->Lenses().InsideAt(slot, {0, 0, size[0], size[1]});
    g.eyes->Lenses().MarkAt(slot, marks);
    Put(setup, g.fields->fov, fov);
    Put(setup, g.fields->FovViewmodel(), fov);
    const auto eye = [&](std::size_t i) {
        const cu::FRotator r = cu::QuatToRotator(eyes[i].turn);
        const Vec3 origin = ToSource(Vec3{eyes[i].at.X, eyes[i].at.Y, eyes[i].at.Z});
        const Part part = PartOf(lenses->eyes[i].fov, all);
        WriteView(setup, *g.fields, origin, ToSource(Rot{r.Pitch, r.Yaw, r.Roll}));
        PutPart(setup, at, part, aspect);
        g_eye = EyeDrawn{true, origin, origin, part, fov, aspect};
    };
    eye(0);
    draw(setup, whatToDraw & ~Eyes::kDrawHud);
    g.eyes->LeftDrawn();
    eye(1);
    const vr::Edges left = headset::EdgesOf(lenses->eyes[0].fov);
    g.eyes->RightDraws(slot, true, (left.right - left.left) / (left.up - left.down));
    draw(setup, whatToDraw | Eyes::kNoMonitors);
    g.eyes->RightDrawn();
    return true;
}

// Draws the frame once for each eye in 3D, with the pose in `setup` already.
template <class Draw>
bool DrawDeep(std::uint8_t* setup, int whatToDraw, const Draw& draw) {
    const std::optional<stereo::Plan> plan = g.eyes->BeginDeep();
    if (!plan) return false;
    const HeldAt unblurred(g.settings.motionBlur, 0);
    const FrameViews f = *LastFrame();
    const double scaleX = 1 / std::tan(f.fov * 3.14159265358979323846 / 360);
    stereo::Depth depth = plan->depth;
    // As the crosshair's own trace goes.
    const Shot shot = ShotOf(f, g.profile.reticle.distanceCm / kInchToCm);
    double x = 0, y = 0;
    if (Project(shot.at, f.posedOrigin, f.posedAngles, f.fov, f.width, f.height, x, y)) {
        const Vec3 ahead = Forward(f.posedAngles);
        const double distance = (shot.at.x - f.posedOrigin.x) * ahead.x + (shot.at.y - f.posedOrigin.y) * ahead.y + (shot.at.z - f.posedOrigin.z) * ahead.z;
        if (distance > 1) depth = g.eyes->AimAt(plan->slot, static_cast<float>(x / f.width), static_cast<float>(y / f.height), distance);
    }
    const double apart = stereo::Separation(depth, scaleX);
    const Vec3 right = RightOf(f.posedAngles);
    const auto aside = [&](double by) { return Vec3{f.posedOrigin.x + right.x * by, f.posedOrigin.y + right.y * by, f.posedOrigin.z + right.z * by}; };
    draw(setup, whatToDraw & ~Eyes::kDrawHud);
    g.eyes->LeftDrawn();
    const Vec3 there = aside(apart);
    WriteView(setup, *g.fields, there, f.posedAngles);
    g_eye = EyeDrawn{false, there, aside(OwnWeaponFov(f) ? WeaponSeparation(apart, f.fov, f.fovViewmodel) : apart), {}, 0, 0};
    g.eyes->RightDraws(plan->slot, false, 0);
    draw(setup, whatToDraw | Eyes::kNoMonitors);
    g.eyes->RightDrawn();
    return true;
}

// Whether 3D and VR find the fields where the view that is drawn has them.
bool EyesFit(const std::uint8_t* setup, int width, int height) {
    static const bool fit = [&] {
        const EyeFields& at = g.eyes->Fields();
        const bool room = SpanOf(at) <= Kept::kMost && Readable(setup, SpanOf(at));
        if (room && !IsShape(setup, at, width, height)) {
            log::Line("3d: a view of %d x %d does not have its shape at +0x%x, so the frames are drawn flat", width, height, at.aspect);
            return false;
        }
        const bool same = room && at.fov == g.fields->fov && at.zNear == g.fields->ZNear();
        if (!same) log::Line("3d: the engine reads its field of view at +0x%x and the frames have it at +0x%x, so they are drawn flat", at.fov, g.fields->fov);
        return same;
    }();
    return fit;
}

// One player's view fills the screen, and it is theirs that is being drawn, not a picture in it.
bool OnePlayerFrame(const std::uint8_t* setup, int whatToDraw) {
    if (!(whatToDraw & Eyes::kDrawHud) || ActiveSlot() != 0 || (g.split && g.split->IsValid(1))) return false;
    if (!g.eyes->FrameBegins() || g.failed || !g.fields) return false;
    int size[2];
    std::memcpy(&size[0], setup + g.fields->width, 4);
    std::memcpy(&size[1], setup + g.fields->height, 4);
    return EyesFit(setup, size[0], size[1]) && g.eyes->Ready(size[0], size[1]);
}

// One RenderView. The game can draw another view in the middle of a player's (a camera's picture, a script's), which has no
// eye, and what it leaves behind is not to be taken for the player's.
class Drawing {
public:
    Drawing() : slot_(ActiveSlot()), eye_(std::exchange(g_eye, std::nullopt)) {
        if (InRange(slot_)) last_ = At(slot_).last, carried_ = At(slot_).carried;
        ++depth_;
    }
    ~Drawing() {
        --depth_;
        g_eye = eye_;
        if (Outer() || !InRange(slot_) || g.failed) return;
        At(slot_).last = last_, At(slot_).carried = carried_;
    }
    Drawing(const Drawing&) = delete;
    Drawing& operator=(const Drawing&) = delete;
    static bool Outer() { return depth_ <= 0; }

private:
    static inline int depth_ = 0;
    const int slot_;
    const std::optional<EyeDrawn> eye_;
    std::optional<FrameViews> last_;
    bool carried_ = false;
};

template <class Draw>
void DrawFrame(std::uint8_t* setup, int whatToDraw, const Draw& draw) {
    const bool outer = Drawing::Outer();
    const Drawing now;
    const bool both = outer && g.eyes && OnePlayerFrame(setup, whatToDraw);
    if (!both || !g.eyes->Lenses().Up() || !DrawInside(setup, whatToDraw, draw)) {
        if (outer && (whatToDraw & Eyes::kDrawHud)) g_vrBody.reset(), g_vrDepth = {};
        SavedView saved;
        const bool applied = Apply(setup, saved);
        if (!applied || !both || g.eyes->Lenses().Up() || !DrawDeep(setup, whatToDraw, draw)) draw(setup, whatToDraw);
        if (applied) Restore(setup, saved);
    }
    Uncarry();
}

#ifdef _WIN64
// The x64 count of arguments is the slots the method reads, which can miss one it only hands on, so every slot that either
// RenderView could take is handed on. What to draw is the last of them.
bool g_threeArguments = false;

void __fastcall DetourAny(UHT_THIS, std::uint8_t* setup, std::uintptr_t second, std::uintptr_t third, std::uintptr_t fourth) {
    DrawFrame(setup, static_cast<int>(g_threeArguments ? third : fourth), [&](std::uint8_t* view, int what) {
        const auto drawn = static_cast<std::uintptr_t>(static_cast<std::uint32_t>(what));
        reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, std::uint8_t*, std::uintptr_t, std::uintptr_t, std::uintptr_t)>(g_original4)(
            UHT_PASS, view, second, g_threeArguments ? drawn : third, g_threeArguments ? fourth : drawn);
    });
}
#else
void __fastcall Detour3(UHT_THIS, std::uint8_t* setup, int clearFlags, int whatToDraw) {
    DrawFrame(setup, whatToDraw, [&](std::uint8_t* view, int what) { g_original3(UHT_PASS, view, clearFlags, what); });
}

void __fastcall Detour4(UHT_THIS, std::uint8_t* setup, void* hudView, int clearFlags, int whatToDraw) {
    DrawFrame(setup, whatToDraw, [&](std::uint8_t* view, int what) { g_original4(UHT_PASS, view, hudView, clearFlags, what); });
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

// A view that RenderView makes out of a lens's, given its part of the lens. The held weapon's comes with the shape of the
// whole screen. The caller gets its own back.
class PushedForLens {
public:
    explicit PushedForLens(std::uint8_t* view) {
        if (!g_eye || !g_eye->inside || !view) return;
        const EyeFields& at = g.eyes->Fields();
        size_ = SpanOf(at);
        if (!Readable(view, size_)) return;
        if (!IsCut(view, at)) return;
        view_ = view;
        std::memcpy(bytes_.data(), view, size_);
        const SourceView v = ReadView(view, *g.fields);
        if (const auto part = PartOfPushed(v.origin, v.fov, g_eye->origin, g_eye->fov, g_eye->part)) PutPart(view, at, *part, g_eye->aspect);
        else PutWhole(view, at);
    }
    ~PushedForLens() {
        if (view_) std::memcpy(view_, bytes_.data(), size_);
    }
    PushedForLens(const PushedForLens&) = delete;
    PushedForLens& operator=(const PushedForLens&) = delete;

private:
    std::uint8_t* view_ = nullptr;
    std::size_t size_ = 0;
    std::array<std::uint8_t, Kept::kMost> bytes_;
};

bool TurnWeaponPass(std::uint8_t* view, SavedPlace& saved) {
    if (!g.fields || !view) return false;
    const std::optional<FrameViews>& f = LastFrame();
    if (!f || !OwnWeaponFov(*f)) return false;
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
    const Vec3& o = g_eye ? g_eye->origin : f->posedOrigin;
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
    const Vec3 from = g_eye ? g_eye->weapon : v.origin;
    // The carried view model is drawn from the posed view as it is.
    if (At(ActiveSlot()).carried) {
        if (!g_eye) return false;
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
        const PushedForLens lens(view);
        SavedPlace saved;
        const bool turned = TurnWeaponPass(view, saved);
        reinterpret_cast<void(__fastcall*)(UHT_THIS_TYPES, Arg<I>...)>(g_push)(UHT_PASS, args...);
        if (turned) std::memcpy(view + g.fields->Origin(), saved.data(), saved.size());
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
    return InRange(slot) ? At(slot).last : kNoFrame;
}

void SetCursorGate(const Surface& surface) { g.surface = &surface; }

int ActiveSplitScreenSlot() { return ActiveSlot(); }

const std::optional<FrameViews>& LastFrameOfEntity(int entity) {
    if (!g.split) return entity == g.engine->GetLocalPlayer() ? g.players[0].last : kNoFrame;
    for (int slot = 0; slot < view::Trackers::kMaxPlayers; ++slot)
        if (g.split->IsValid(slot) && g.split->PlayerEntity(slot) == entity) return At(slot).last;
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

void InstallWeaponView(const RendererPush& push, const Image& engine, bool declared) {
    g_weaponDeclared = declared;
    void* const renderer = engine.Read<void*>(push.holder);
    if (!renderer) throw std::runtime_error("the renderer IVRenderView::Push3DView hands its views to is not made yet");
    if (push.offset % sizeof(Va) != 0 || push.offset >= 0x100 * sizeof(Va))
        throw std::runtime_error("IVRenderView::Push3DView calls the renderer's slot at +0x" + std::to_string(push.offset) +
                                 ", which is not a vtable slot");
    if (!Readable(renderer, sizeof(void*))) throw std::runtime_error("the renderer IVRenderView::Push3DView hands its views to does not read");
    const auto* const vtable = *static_cast<const Va* const*>(renderer);
    if (!Readable(vtable, push.offset + sizeof(Va))) throw std::runtime_error("the renderer's vtable does not read up to Push3DView");
    const Va target = vtable[push.offset / sizeof(Va)];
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

void InstallEyes(const EyesFound& found, const HeldSettings& settings, const std::string& notInside) {
    g.settings = settings;
    g.eyes = new Eyes(found, g.profile.stereo.screenM * 100 / kInchToCm, g.profile.stereo.off, notInside);
}

}  // namespace uht::source
