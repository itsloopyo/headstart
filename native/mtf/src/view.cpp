// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/hooks/hook_or_point.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "first_person.h"
#ifndef _WIN64
#include "draw_view.h"
#include "fps_controls.h"
#endif
#include "game_fov.h"
#include "game_screen.h"
#include "gates.h"
#include "gui_reticle.h"
#include "head_turn.h"
#include "hud_shape.h"
#include "hook.h"
#include "mem.h"
#include "mtf_math.h"
#include "props.h"
#include "state.h"
#include "window_aspect.h"

namespace uht::mtf::view {
namespace {

namespace log = ::cameraunlock::logging;

// How many distinct updates the camera system's classes may give.
constexpr int kMaxUpdates = 4;
// How far into a camera system of a class the registry gives no size the
// first viewport is looked for.
constexpr std::uint32_t kUnsizedSystemSpan = 0x400;

#ifdef _WIN64
// Monster Hunter: World's sMhCamera update (exe+1ac42f0) and sCamera's
// (exe+228eb60) read only `this` (read 2026-11-12); the other argument
// registers go on to the game's own as they came.
using UpdateFn = std::uintptr_t (*)(void* self, void* a2, void* a3, void* a4);
#else
using UpdateFn = void(__fastcall*)(void* self, void* edx);
#endif

// uCamera's fields, by their offsets; `aspect` 0 where the class registers it
// through an accessor.
struct Fields {
    std::uint32_t eye = 0, target = 0, up = 0, fov = 0, aspect = 0, nearPlane = 0;
};

// sCamera::Viewport's fields, by their offsets, read with [players] only.
// `visible` is 0 where the class registers no mVisible: a viewport is then
// drawn while bit 0 of its mAttr, at `attr`, is set, which is the bit the
// camera system's own draw loop tests (re5dx9.exe 0x442036 to 0x442056: a
// viewport is skipped unless (mAttr & 1); the byte before mNo it also tests
// is set to 1 when the viewport is made, 0x439953, and not written by the
// camera code after that, read 2026-12-09).
struct ViewportFields {
    std::uint32_t visible = 0, region = 0, attr = 0;
};

// The camera's posed eye, target and up, written in place of its own. The FOV
// and near plane too while first person sets them.
struct Saved {
    V3 eye, target, up;
    V3 posedEye, posedTarget, posedUp;
    // Whether the near plane, and the FOV, were written.
    bool lens = false, lensFov = false;
    float fov = 0, nearPlane = 0, posedFov = 0, posedNear = 0;
    // The FOV high the frame is drawn with and the camera's aspect.
    double drawFovY = 0, aspect = 0;
};

// A viewport and the local player it is drawn for.
struct Seat {
    int index = 0;
    // "player 2: " before this player's log lines; empty for player one.
    std::string label;
    std::unique_ptr<uht::view::PoseApplier> applier;
    // GameFov: the FOV the frame is drawn at, from the game's own.
    std::optional<uht::view::FovOverride> fov;
    std::unique_ptr<FirstPerson> fp;
    std::unique_ptr<HeadTurn> head;
    std::string lastHeld;
    // The class of camera the viewport drew from last frame.
    std::uintptr_t lastCameraVtable = 0;
    bool loggedFirst = false;

    // This update's.
    std::uintptr_t camera = 0, player = 0;
    bool visible = false, panel = false, posed = false;
    // The width over height of the viewport's part of the window, and its
    // width and height in back buffer pixels; 0 unread.
    double shape = 0, regionW = 0, regionH = 0;
    Saved saved;
};

struct State {
    const dti::Registry* reg = nullptr;
    uht::view::Trackers* trackers = nullptr;
    std::uintptr_t cameraDti = 0;
    std::set<std::uintptr_t> viewportVtables;
    Fields fields;
    std::unique_ptr<state::Singletons> singletons;
    std::unique_ptr<Gates> gates;
    // One for each local player, player one's first.
    std::vector<Seat> seats;
    std::optional<ViewportFields> viewport;
    bool zoom = false, horizon = false;
    uht::view::LeanQuery lean;
    // The viewports' offsets in a camera system, one a seat, by the system's vtable.
    std::unordered_map<std::uintptr_t, std::vector<std::uint32_t>> viewportsAt;
    // Whether a vtable is a uCamera's.
    std::unordered_map<std::uintptr_t, bool> isCamera;
    int depth = 0;
    std::unique_ptr<reticle::GuiReticle> guiReticle;
    bool loggedNoViewport = false, saidFovWritten = false;
};
State* g = nullptr;
std::array<UpdateFn, kMaxUpdates> g_update{};
// The last update's cameras, for the reticle (read from the HUD's thread).
std::mutex g_frameLock;
std::array<Frame, uht::view::Trackers::kMaxPlayers> g_frames;
std::size_t g_players = 1;

using mem::kPtr;
using mem::ReadF;
using mem::ReadPtr;
using mem::ReadV3;

const char* NameOr(const dti::Class* cls, const char* otherwise) { return cls ? cls->name.c_str() : otherwise; }

bool SameV3(std::uintptr_t at, const V3& v) {
    const float* f = reinterpret_cast<const float*>(at);
    return f[0] == static_cast<float>(v.x) && f[1] == static_cast<float>(v.y) && f[2] == static_cast<float>(v.z);
}

void WriteF(std::uintptr_t at, float v) { std::memcpy(reinterpret_cast<void*>(at), &v, 4); }

// The camera system's first viewports, one a seat: the first pointers in it
// that are a viewport's vtable, found once for each class of system. Empty
// when it holds none.
const std::vector<std::uint32_t>& ViewportsOf(std::uintptr_t system) {
    static const std::vector<std::uint32_t> kNone;
    std::uintptr_t vt = 0;
    if (!ReadPtr(system, vt)) return kNone;
    if (const auto it = g->viewportsAt.find(vt); it != g->viewportsAt.end()) return it->second;
    const dti::Class* cls = g->reg->OfVtable(vt);
    const std::uint32_t size = cls && cls->size ? cls->size : kUnsizedSystemSpan;
    std::vector<std::uint32_t>& at = g->viewportsAt[vt];
    for (std::uint32_t off = kPtr; off + 2 * kPtr <= size && at.size() < g->seats.size(); off += kPtr) {
        std::uintptr_t v = 0;
        if (!ReadPtr(system + off, v)) break;
        if (g->viewportVtables.count(v)) at.push_back(off);
    }
    if (!at.empty()) log::Line("view: %s's first viewport is at +0x%X", NameOr(cls, "the camera system"), at.front());
    else if (!g->loggedNoViewport) {
        g->loggedNoViewport = true;
        log::Line("view: no viewport found in %s, so no pose goes on", NameOr(cls, "the camera system"));
    }
    for (std::size_t i = 1; i < at.size(); ++i) log::Line("view: player %zu's viewport is at +0x%X", i + 1, at[i]);
    if (!at.empty() && at.size() < g->seats.size())
        log::Line("view: %s holds %zu viewports for %zu players, so the rest have no view", NameOr(cls, "the camera system"), at.size(),
                  g->seats.size());
    return at;
}

bool IsCamera(std::uintptr_t object) {
    std::uintptr_t vt = 0;
    if (!ReadPtr(object, vt)) return false;
    if (const auto it = g->isCamera.find(vt); it != g->isCamera.end()) return it->second;
    const dti::Class* cls = g->reg->OfVtable(vt);
    const bool is = cls && g->reg->DerivesFrom(cls->dti, g->cameraDti);
    g->isCamera[vt] = is;
    if (!is) log::Line("view: a viewport's camera is a %s, not a uCamera, so no pose goes on with it", NameOr(cls, "class the registry does not know"));
    return is;
}

std::string Logged(Seat& seat, std::string why) {
    if (why != seat.lastHeld) {
        log::Line(why.empty() ? "%sgate: open" : "%sgate: held, %s", seat.label.c_str(), why.c_str());
        seat.lastHeld = why;
    }
    return why;
}

// Whether the viewport at `vp` is drawn, and its part of the window, which the
// game keeps in back buffer pixels: left, top, right and bottom. The camera
// system works the region out in the update about to run, so this is the last
// frame's.
void ReadViewport(std::uintptr_t vp, Seat& seat) {
    seat.visible = true;
    seat.shape = seat.regionW = seat.regionH = 0;
    if (!g->viewport) return;
    if (g->viewport->visible) {
        std::uint8_t visible = 0;
        seat.visible = cameraunlock::memory::SafeCopy(&visible, vp + g->viewport->visible, 1) && visible;
    } else {
        std::uint32_t attr = 0;
        seat.visible = cameraunlock::memory::SafeCopy(&attr, vp + g->viewport->attr, sizeof attr) && (attr & 1) != 0;
    }
    std::array<std::int32_t, 4> r{};
    if (cameraunlock::memory::SafeCopy(r.data(), vp + g->viewport->region, sizeof r) && r[2] > r[0] && r[3] > r[1]) {
        seat.regionW = r[2] - r[0];
        seat.regionH = r[3] - r[1];
        seat.shape = seat.regionW / seat.regionH;
    }
}

// Split screen: a viewport not the window's shape while more than one is
// drawn. The FOV and zoom references are of one shape of picture, so both
// start again when that changes.
void SettlePanels() {
    if (!g->viewport) return;
    const bool several = std::count_if(g->seats.begin(), g->seats.end(), [](const Seat& s) { return s.visible && s.camera; }) > 1;
    double w = 0, h = 0;
    const bool sized = several && uht::screen::GameWindowSize(w, h);
    for (Seat& seat : g->seats) {
        const bool panel = sized && seat.visible && seat.camera && seat.shape > 0 && !uht::hud::SameShape(seat.shape, w / h);
        if (panel == seat.panel) continue;
        seat.panel = panel;
        seat.fov->ResetReference();
        if (seat.applier) seat.applier->ResetZoomReference();
        if (panel) log::Line("%sview: split screen, in a panel %.3f:1", seat.label.c_str(), seat.shape);
        else log::Line("%sview: no longer in a split screen's panel", seat.label.c_str());
    }
}

// Puts the head pose on the seat's camera; false when none goes on.
bool Pose(Seat& seat) {
    const std::uintptr_t camera = seat.camera;
    Saved& s = seat.saved;
    FirstPerson* const fp = seat.fp.get();
    const Fields& f = g->fields;
    if (!ReadV3(camera + f.eye, s.eye) || !ReadV3(camera + f.target, s.target) || !ReadV3(camera + f.up, s.up)) return false;
    const double dist = Length(s.target - s.eye);
    if (dist <= 0) return false;
    const Axes clean = AxesOf(s.eye, s.target, s.up);
    Vec3 location{};
    Rot rotation{};
    ToShared(clean, s.eye, location, rotation);
    float fovY = 0, aspect = 0;
    if (!ReadF(camera + f.fov, fovY)) return false;
    if (seat.panel) aspect = static_cast<float>(seat.shape);
    else if (!(f.aspect ? ReadF(camera + f.aspect, aspect) : WindowAspect(aspect))) return false;
    // What holds the pose holds first person too, whether tracking is on or not, apart from
    // the cutscene and conversation gates, which CutsceneLifted tells apart.
    const std::uintptr_t player = seat.player;
    const auto heldBy = [camera, player] { return g->gates->HeldBy(camera, player); };
    const ::uht::profile::FirstPersonAnswer firstPersonHeld =
        fp ? ::uht::profile::AskForFirstPerson(heldBy) : ::uht::profile::FirstPersonAnswer{"", false};
    const std::string held = Logged(seat, firstPersonHeld.standsForPose ? firstPersonHeld.held : heldBy());
    double drawFovY = fovY;
    uht::view::DrawnFov drawnFov = drawFovY;
    if (fp) drawnFov = fp->Frame(camera, !firstPersonHeld.held.empty(), location, rotation, drawFovY);
    s.aspect = aspect;
    if (!seat.loggedFirst) {
        seat.loggedFirst = true;
        log::Line("%sview: first frame, eye (%.1f %.1f %.1f) forward (%.3f %.3f %.3f) up (%.3f %.3f %.3f), fov %.1f deg high at aspect %.3f; "
                  "pitch %.1f yaw %.1f roll %.1f",
                  seat.label.c_str(), s.eye.x, s.eye.y, s.eye.z, clean.forward.x, clean.forward.y, clean.forward.z, clean.up.x, clean.up.y, clean.up.z, fovY,
                  aspect, rotation.pitch, rotation.yaw, rotation.roll);
    }
    // The same view's FOV across the same aspect, so whose it is stays.
    drawnFov.deg = HorizontalFovDeg(drawFovY, aspect);
    const bool readsAim = g->gates->ReadsAim();
    const bool aiming = readsAim && g->gates->Aiming(player);
    std::function<bool()> aimingNow;
    if (readsAim) aimingNow = [aiming] { return aiming; };
    seat.applier->Compute(camera, location, rotation, drawnFov, [&held] { return held; }, g->lean, aimingNow);
    // First person moves the view whether or not a head pose goes on.
    const bool flying = fp && fp->Flying();
    const bool moved = fp && (fp->FromEye() || flying);
    // GameFov: uCamera.mFov is vertical degrees. The applier was handed the game's own FOV, so
    // zoom compensation is the same at any GameFov; the frame and the reticle take the rescaled
    // one. A first person at the profile's FOV makes that the un-zoomed FOV GameFov replaces.
    const double ownFov = fp ? fp->Section().fov : 0;
    seat.fov->SetOwn(drawnFov.whose == uht::view::DrawnFov::Whose::GameCamera ? 0.0 : ownFov,
                   drawnFov.whose == uht::view::DrawnFov::Whose::FirstPerson ? 1.0 : drawnFov.share);
    // A frame a gate holds (a menu, a cutscene), a flight or the sights up is kept out of the un-zoomed reference.
    const double gameFovY = drawFovY;
    drawFovY = seat.fov->Draw(gameFovY, flying || aiming || !held.empty(), ::cameraunlock::camera::FovAxis::Vertical, aspect);
    s.drawFovY = drawFovY;
    const bool widened = drawFovY != fovY;
    pose::HeadPose head;
    if (!seat.applier->Last(head) && !moved && !widened) return false;
    s.fov = fovY;
    s.posedFov = static_cast<float>(drawFovY);
    s.lensFov = widened;
    if (widened) WriteF(camera + f.fov, s.posedFov);
    if (moved) {
        s.lens = ReadF(camera + f.nearPlane, s.nearPlane);
        s.posedNear = static_cast<float>(std::min<double>(s.nearPlane, fp->Section().nearClipM * 100.0));
        if (s.lens) WriteF(camera + f.nearPlane, s.posedNear);
    }
    const Axes posed = AxesFromShared(rotation);
    s.posedEye = FromSharedPoint(location);
    s.posedTarget = s.posedEye + posed.forward * dist;
    s.posedUp = posed.up;
    mem::StoreV3(camera + f.eye, s.posedEye);
    mem::StoreV3(camera + f.target, s.posedTarget);
    mem::StoreV3(camera + f.up, s.posedUp);
    return true;
}

// The seat's tracker, listened for from now on.
void OpenSeat(Seat& seat) {
    seat.applier = std::make_unique<uht::view::PoseApplier>(g->trackers->Of(seat.index));
    if (seat.index > 0) seat.applier->SetLogLabel("player " + std::to_string(seat.index + 1));
    seat.applier->SetZoomCompensation(g->zoom);
    seat.applier->SetHorizonLean(g->horizon);
}

// What the update left in a field it was handed posed goes back clean, unless
// the update wrote its own.
void Restore(std::uintptr_t camera, const Saved& s) {
    const Fields& f = g->fields;
    if (SameV3(camera + f.eye, s.posedEye)) mem::StoreV3(camera + f.eye, s.eye);
    if (SameV3(camera + f.target, s.posedTarget)) mem::StoreV3(camera + f.target, s.target);
    if (SameV3(camera + f.up, s.posedUp)) mem::StoreV3(camera + f.up, s.up);
    float v = 0;
    if (s.lensFov && ReadF(camera + f.fov, v)) {
        if (v == s.posedFov) WriteF(camera + f.fov, s.fov);
        else if (!g->saidFovWritten) {
            g->saidFovWritten = true;
            log::Line("view: the camera update wrote its own FOV (%.2f) over the one drawn (%.2f), so it is left (said once)", v, s.posedFov);
        }
    }
    if (s.lens && ReadF(camera + f.nearPlane, v) && v == s.posedNear) WriteF(camera + f.nearPlane, s.nearPlane);
}

void Publish(const Seat& seat) {
    const Saved& saved = seat.saved;
    std::lock_guard<std::mutex> lock(g_frameLock);
    Frame& frame = g_frames.at(seat.index);
    ++frame.serial;
    frame.posed = seat.posed;
    frame.drawn = seat.visible && seat.camera;
    frame.player = seat.player;
    frame.panel = seat.panel;
    frame.panelW = seat.regionW;
    frame.panelH = seat.regionH;
    // Kept on frames drawn as the game left them too, so the crosshair can tell its HUD's place while the pose is held.
    if (saved.aspect > 0) frame.aspect = saved.aspect;
    if (!seat.posed) return;
    frame.cleanEye = saved.eye;
    frame.cleanTarget = saved.target;
    frame.eye = saved.posedEye;
    frame.target = saved.posedTarget;
    frame.up = saved.posedUp;
    frame.fovY = saved.drawFovY;
}

// This frame's camera and player for the seat, from its viewport at `vp` (0
// when the system holds none for it).
void Look(Seat& seat, std::uintptr_t vp) {
    seat.saved = {};
    seat.player = 0;
    if (vp) ReadViewport(vp, seat);
    else seat.visible = false;
    const std::string which = seat.index == 0 ? "the first viewport" : "player " + std::to_string(seat.index + 1) + "'s viewport";
    // A hidden viewport may keep a camera the game has freed.
    if (seat.index > 0 && !seat.visible) vp = 0;
    std::uintptr_t camera = 0, cameraVt = 0;
    if (vp && ReadPtr(vp + kPtr, camera) && camera && ReadPtr(camera, cameraVt) && cameraVt != seat.lastCameraVtable)
        log::Line("view: %s now draws from a %s", which.c_str(), NameOr(g->reg->OfVtable(cameraVt), "class the registry does not know"));
    if (vp && !camera && seat.lastCameraVtable) log::Line("view: %s has no camera", which.c_str());
    seat.lastCameraVtable = camera ? cameraVt : 0;
    seat.camera = vp && camera && IsCamera(camera) ? camera : 0;
    // One camera in two viewports is the earlier seat's.
    for (const Seat& other : g->seats)
        if (other.index < seat.index && other.camera == seat.camera) seat.camera = 0;
    if (seat.camera && seat.fp && (g->seats.size() > 1 || g->gates->ReadsPlayer())) seat.player = seat.fp->Player(seat.camera);
    if (seat.applier || !seat.player) return;
    OpenSeat(seat);
}

#ifdef _WIN64
#define UHT_UPDATE_PARAMS void *self, void *a2, void *a3, void *a4
#define UHT_UPDATE_ARGS self, a2, a3, a4
#define UHT_UPDATE_RETURN std::uintptr_t
#else
#define UHT_UPDATE_PARAMS void *self, void *edx
#define UHT_UPDATE_ARGS self, edx
#define UHT_UPDATE_RETURN void
#endif

template <int N>
UHT_UPDATE_RETURN __fastcall Update(UHT_UPDATE_PARAMS) {
    // The base class's update, called from the game's own: the pose is on already.
    if (g->depth > 0) {
        ++g->depth;
#ifdef _WIN64
        const std::uintptr_t r = g_update[N](UHT_UPDATE_ARGS);
        --g->depth;
        return r;
#else
        g_update[N](UHT_UPDATE_ARGS);
        --g->depth;
        return;
#endif
    }
    const std::uintptr_t system = reinterpret_cast<std::uintptr_t>(self);
    const std::vector<std::uint32_t>& viewports = ViewportsOf(system);
    // Before any pose goes on, so each player is found from the clean camera;
    // the turn is the one the last frame was drawn with.
    for (Seat& seat : g->seats) {
        const std::size_t i = static_cast<std::size_t>(seat.index);
        Look(seat, i < viewports.size() ? system + viewports[i] : 0);
        if (seat.head && seat.applier) seat.head->Turn(seat.camera, seat.posed, *seat.applier);
    }
    SettlePanels();
    // Only player one's first person has controls.
    const Seat& one = g->seats.front();
    const bool posing = one.fp && one.fp->Section().controls && one.camera;
#ifndef _WIN64
    if (posing) fps::Posing(true);
#endif
    for (Seat& seat : g->seats) {
        seat.posed = seat.camera && seat.applier && Pose(seat);
        if (seat.index == 0 && posing) seat.fp->Publish(seat.camera, seat.posed);
        Publish(seat);
    }
    // Each camera update, so a HUD on the crosshair is moved while the frame
    // is drawn from this camera and put back once it is not.
    if (g->guiReticle) {
        // Left 0 by 0 when the window's size does not read, which Move holds the crosshair for.
        double w = 0, h = 0;
        uht::screen::GameWindowSize(w, h);
        g->guiReticle->Move(LastFrame(), w, h);
    }
    ++g->depth;
#ifdef _WIN64
    const std::uintptr_t r = g_update[N](UHT_UPDATE_ARGS);
#else
    g_update[N](UHT_UPDATE_ARGS);
#endif
    --g->depth;
#ifndef _WIN64
    const Fields& f = g->fields;
    for (const Seat& seat : g->seats) {
        const Saved& s = seat.saved;
        if (seat.posed && SameV3(seat.camera + f.eye, s.posedEye) && SameV3(seat.camera + f.target, s.posedTarget) &&
            SameV3(seat.camera + f.up, s.posedUp))
            draw_view::Keep(seat.index, seat.camera);
        else
            draw_view::Drop(seat.index);
    }
#endif
    for (const Seat& seat : g->seats)
        if (seat.posed) Restore(seat.camera, seat.saved);
#ifdef _WIN64
    return r;
#else
    if (posing) fps::Posing(false);
#endif
}

void* DetourAt(int i) {
    switch (i) {
        case 0: return reinterpret_cast<void*>(&Update<0>);
        case 1: return reinterpret_cast<void*>(&Update<1>);
        case 2: return reinterpret_cast<void*>(&Update<2>);
        case 3: return reinterpret_cast<void*>(&Update<3>);
    }
    throw std::logic_error("no detour for that many camera updates");
}

// A field registered through an accessor is handed over as the object itself
// (+0x0, its vtable), so it has no place to read: 0 for those when `accessorOk`,
// else a throw.
std::uint32_t FieldOf(const image::Image& img, const dti::Registry& reg, const dti::Class& camera, const char* name, bool accessorOk = false) {
    const auto f = props::Find(img, reg, camera, name);
    if (!f) throw std::runtime_error(std::string("uCamera's ") + name + " was not found in its createProperty");
    if (f->offset == 0 && !accessorOk) throw std::runtime_error(std::string("uCamera's ") + name + " is registered through an accessor, not a field");
    return f->offset;
}

// Every class of camera system's update, once each, hooked.
// The camera system's per-frame update, at `slot`: RE5's sBioCamera and
// RE6's sCamera both make every viewport's view and projection there.
void HookUpdates(const image::Image& img, const dti::Registry& reg, const dti::Class& system, int slot) {
    // Each update, with the vtable entries that hold it.
    std::map<std::uintptr_t, std::vector<std::uintptr_t>> updates;
    for (const auto& [dti, cls] : reg.All()) {
        if (!reg.DerivesFrom(dti, system.dti)) continue;
        for (std::uintptr_t vt : cls.vtables) {
            std::uintptr_t fn = 0;
            if (!img.Ptr(dti::Slot(vt, slot), fn) || !img.InCode(fn)) throw std::runtime_error(cls.name + "'s update is not code");
            if (!updates.count(fn)) log::Line("view: %s's update at %s", cls.name.c_str(), img.Name(fn).c_str());
            updates[fn].push_back(dti::Slot(vt, slot));
        }
    }
    if (updates.empty()) throw std::runtime_error("no class of camera system has a vtable");
    if (updates.size() > kMaxUpdates) throw std::runtime_error("the camera system's classes give more updates than are hooked");
    int i = 0;
    for (const auto& [fn, entries] : updates) {
        std::vector<void**> slots;
        for (const std::uintptr_t entry : entries) slots.push_back(reinterpret_cast<void**>(entry));
        ::cameraunlock::hooks::HookOrPointVtables(reinterpret_cast<void*>(fn), slots, DetourAt(i), reinterpret_cast<void**>(&g_update[i]),
                                                  g_pointedVtables, "the camera update (" + img.Name(fn) + ")");
        if (reinterpret_cast<std::uintptr_t>(g_update[i]) == fn)
            log::Line("view: no memory near %s for a hook, so its %zu vtable entries call the detour", img.Name(fn).c_str(), entries.size());
        ++i;
    }
}

}  // namespace

void Install(const image::Image& img, const dti::Registry& reg, uht::view::Trackers& trackers, const Config& config,
             const profile::Profile& profile, const uht::view::LeanQuery& lean) {
    g = new State();
    g->reg = &reg;
    g->trackers = &trackers;
    g->lean = lean;
    g->zoom = profile.zoom.enabled;
    g->horizon = profile.position.horizon;
    const dti::Class* camera = reg.Named("uCamera");
    const dti::Class* system = reg.Named("sCamera");
    const dti::Class* viewport = reg.Named("sCamera::Viewport");
    if (!camera || !system || !viewport) throw std::runtime_error("the registry has no uCamera, sCamera or sCamera::Viewport");
    g->cameraDti = camera->dti;
    g->viewportVtables.insert(viewport->vtables.begin(), viewport->vtables.end());
    if (g->viewportVtables.empty()) throw std::runtime_error("sCamera::Viewport has no vtable");
    g->fields = {FieldOf(img, reg, *camera, "mCameraPos"), FieldOf(img, reg, *camera, "mTargetPos"), FieldOf(img, reg, *camera, "mCameraUp"),
                 FieldOf(img, reg, *camera, "mFov"), FieldOf(img, reg, *camera, "mAspect", true), FieldOf(img, reg, *camera, "mNearPlane")};
    log::Line("view: uCamera's eye at +0x%X, target +0x%X, up +0x%X, fov +0x%X, aspect +0x%X", g->fields.eye, g->fields.target,
              g->fields.up, g->fields.fov, g->fields.aspect);
    if (!g->fields.aspect) log::Line("view: uCamera's aspect is behind an accessor, so the frame takes the game window's");
    const dti::SystemUpdate update = dti::FindSystemUpdate(img, *system);
    if (g->fields.aspect && g->fields.aspect != update.aspect) {
        char why[160];
        std::snprintf(why, sizeof(why), "sCamera's update stores the aspect at +0x%X, not at +0x%X where uCamera registers it", update.aspect,
                      g->fields.aspect);
        throw std::runtime_error(why);
    }
    log::Line("view: a system's update is at its vtable's slot %d, where sCamera's stores the camera's aspect at +0x%X", update.slot, update.aspect);
    g->singletons = std::make_unique<state::Singletons>(img, reg);
    g->gates = std::make_unique<Gates>(img, reg, profile, *g->singletons);
    int players = profile.players.viewports;
    if (players > 1) {
        const auto visible = props::Find(img, reg, *viewport, "mVisible");
        const auto attr = props::Find(img, reg, *viewport, "mAttr");
        const auto region = props::Find(img, reg, *viewport, "mRegion");
        const bool regionHeld = region && region->offset && region->type == props::Type::Rect;
        if (regionHeld && visible && visible->offset && visible->type == props::Type::Bool) {
            g->viewport = ViewportFields{visible->offset, region->offset, 0};
            log::Line("view: the first %d viewports are a local player's each (mVisible at +0x%X, mRegion at +0x%X)", players, visible->offset,
                      region->offset);
        } else if (regionHeld && attr && attr->offset && (attr->type == props::Type::U32 || attr->type == props::Type::S32)) {
            g->viewport = ViewportFields{0, region->offset, attr->offset};
            log::Line("view: the first %d viewports are a local player's each, drawn while bit 0 of mAttr (+0x%X) is set, as sCamera::Viewport "
                      "registers no mVisible (mRegion at +0x%X)",
                      players, attr->offset, region->offset);
        } else {
            players = 1;
            log::Line("view: sCamera::Viewport registers no mVisible flag or 32-bit mAttr, or no mRegion rect, so only player one is tracked");
        }
    }
    g->seats.resize(players);
    for (int i = 0; i < players; ++i) {
        Seat& seat = g->seats[i];
        seat.index = i;
        if (i > 0) seat.label = "player " + std::to_string(i + 1) + ": ";
        seat.fov.emplace(i == 0 ? std::string("the view") : "player " + std::to_string(i + 1) + "'s view", profile.keepGameFov);
        if (profile.firstPerson)
            seat.fp = std::make_unique<FirstPerson>(img, reg, *profile.firstPerson, *g->singletons, g->fields.eye, g->fields.target, g->fields.up, i);
        // The profile reader lets [head] in only with [first_person] follow.
        if (profile.head) seat.head = std::make_unique<HeadTurn>(img, reg, *profile.head, *g->singletons, *seat.fp);
    }
    {
        std::lock_guard<std::mutex> lock(g_frameLock);
        g_players = g->seats.size();
    }
    OpenSeat(g->seats.front());
    if (profile.reticle && !profile.reticle->gui.empty())
        g->guiReticle = std::make_unique<reticle::GuiReticle>(img, reg, *profile.reticle, *g->singletons);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*profile.worldSpaceYaw);
    HookUpdates(img, reg, *system, update.slot);
#ifndef _WIN64
    draw_view::Install(img, reg, {g->fields.eye, g->fields.target, g->fields.up, g->fields.fov}, update.slot);
#endif
}

Frame LastFrame() {
    std::lock_guard<std::mutex> lock(g_frameLock);
    return g_frames.front();
}

std::vector<Frame> LastFrames() {
    std::lock_guard<std::mutex> lock(g_frameLock);
    return {g_frames.begin(), g_frames.begin() + g_players};
}

bool ReadsAim() { return g && g->gates->ReadsAim(); }

void ToggleFirstPerson() {
    if (!g || !g->seats.front().fp) return;
    g->seats.front().fp->Toggle();
}

}  // namespace uht::mtf::view
