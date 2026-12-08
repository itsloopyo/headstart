// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "id_view_hook.h"

#include <Windows.h>

#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "feature_log.h"
#include "id_frame.h"
#include "id_gates.h"
#include "id_hook.h"
#include "id_hud.h"
#include "id_lean.h"
#include "id_rig.h"
#include "id_weapon.h"
#include "live_objects.h"
#include "pose_applier.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idt::view_hook {
namespace {

namespace log = ::cameraunlock::logging;

// Setup runs more than once a frame; a call this soon after the frame's first,
// with the same clean view, gets the same pose.
constexpr double kSameFrameMs = 2.0;
// Setup calls logged at startup, to show which threads call it and with what.
constexpr int kFirstCallsLogged = 6;
// More players than this in idGameLocal.playerEntities is not a live list.
constexpr std::int32_t kMaxPlayers = 64;

const cameraunlock::memory::ProcessMemory g_mem;

struct State {
    const Discovery* d = nullptr;
    profile::Profile profile;
    double cmPerUnit = 2.54;
    std::unique_ptr<LiveObject> game;
    std::map<std::string, std::unique_ptr<LiveObject>> classes;
    std::vector<BoundGate> gates;
    std::vector<BoundPath> aiming;
    std::unique_ptr<LeanTrace> lean;
    std::unique_ptr<view::PoseApplier> applier;
    std::atomic<DWORD> frameThread{0};
};

State g;
// Setup's arguments after the view differ by game: four ints in Wolfenstein,
// two pointers in Dishonored 2 (dishonored-2-headtracking src/hooks/camera_hook.cpp:19).
// Each is passed on as the whole register or stack slot the caller filled.
using SetupFn = void(__fastcall*)(void*, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
std::atomic<SetupFn> g_original{nullptr};

// What one Setup call wrote, put back when it returns. Per thread: a call is
// paired with its own return.
struct Written {
    std::uintptr_t view = 0;
    Vec3 origin;
    Mat3 axis;
};
thread_local Written t_written;

std::uintptr_t RootOf(const Path& path) {
    if (path.classRoot) return g.classes.at(path.root)->Get();
    if (path.root == "game") return g.game->Get();
    return g.d->clientGlobal ? g_mem.Ptr(g.d->clientGlobal) : 0;
}

std::optional<double> ReadPath(const BoundPath& b) { return Read(g_mem, b, RootOf(b.path)); }

#ifdef UHT_DEV_INPUT
// Dev builds: each [[gate]] path's value as it changes, so a rig can see what a
// candidate reads in a cutscene, on death or in a menu. Every gate is read each
// frame, before the level and pause checks and whichever gate blocks first, so
// none goes unseen. A value is compared as printed (NaN equals NaN, and a change
// past the printed digits is not a change), and each gate has its own budget so
// one that keeps changing cannot silence the others.
void NoteGateValues() {
    constexpr int kPerGate = 80;
    struct Seen {
        std::string text;
        int logged = 0;
    };
    static std::map<std::size_t, Seen> last;
    for (std::size_t i = 0; i < g.gates.size(); ++i) {
        const std::string& path = g.gates[i].gate.path.text;
        const std::optional<double> v = ReadPath(g.gates[i].path);
        char buf[48];
        if (v) std::snprintf(buf, sizeof(buf), "reads %.9g", *v);
        else std::snprintf(buf, sizeof(buf), "does not read");
        Seen& seen = last[i];
        if (seen.logged > 0 && seen.text == buf) continue;
        seen.text = buf;
        if (seen.logged == kPerGate) {
            ++seen.logged;
            log::Line("gates: %s changed %d times, no longer logged", path.c_str(), kPerGate);
        }
        if (seen.logged > kPerGate) continue;
        ++seen.logged;
        log::Line("gates: %s %s", path.c_str(), buf);
    }
}
#endif

// Why the pose is held off this frame; empty when it applies.
std::string HeldBy() {
    const Layout& l = g.d->layout;
#ifdef UHT_DEV_INPUT
    NoteGateValues();
#endif
    if (g.profile.levelGate || g.profile.pausedGate) {
        const std::uintptr_t game = g.game->Get();
        if (!game) return "no level loaded";
        if (g.profile.levelGate) {
            const std::int32_t state = g_mem.Or0<std::int32_t>(game + static_cast<std::uintptr_t>(l.gamestate));
            if (state != l.gameStateActive) return "not in a level (gamestate " + std::to_string(state) + ")";
        }
        if (g.profile.pausedGate && g_mem.Or0<std::uint8_t>(game + static_cast<std::uintptr_t>(l.paused)))
            return "paused";
    }
    return GateHold(g.gates, ReadPath);
}

bool Aiming() {
    for (const BoundPath& b : g.aiming)
        if (ReadsTruthy(ReadPath, b)) return true;
    return false;
}

void NoteFirstCalls(std::uintptr_t view, const Vec3& org, const Mat3& axis, double fov) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) >= kFirstCallsLogged) return;
    log::Line("view: Setup on thread %lu, view 0x%llx, eye (%.1f %.1f %.1f) forward (%.3f %.3f %.3f), fov_y %.2f, %.2f ms after the last",
              GetCurrentThreadId(), static_cast<unsigned long long>(view), org.x, org.y, org.z, axis.m[0], axis.m[1],
              axis.m[2], fov, g.applier->MsSinceComputed());
}

// Whether the view is a camera worth posing; logs the first of each kind
// passed over.
bool Usable(const Vec3& org, const Mat3& axis) {
    if (!Finite(org) || !Orthonormal(axis)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true))
            log::Line("view: a Setup call's view is not a usable camera (eye %g %g %g, forward %g %g %g); such calls are left alone",
                      org.x, org.y, org.z, axis.m[0], axis.m[1], axis.m[2]);
        return false;
    }
    // A view still at its default placement is no camera: Void's "press any
    // key" load screen draws one at fov 90, and posing it would also count that
    // 90 into the zoom reference.
    if (Unplaced(org, axis)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true))
            log::Line("view: a Setup call's view is at the origin facing down X, a view nothing placed; such calls are left alone");
        return false;
    }
    return true;
}

// The pose for this Setup call. The first thread to call Setup runs the frame
// and computes it; other threads' calls get the frame's last pose.
void Pose(const Vec3& org, const Mat3& axis, double fov, uht::Vec3& eye, uht::Rot& rot) {
    DWORD owner = g.frameThread.load();
    if (!owner && g.frameThread.compare_exchange_strong(owner, GetCurrentThreadId())) {
        owner = GetCurrentThreadId();
        log::Line("view: thread %lu runs the frame; other threads' Setup calls get its pose", owner);
    }
    if (owner != GetCurrentThreadId()) {
        g.applier->ApplyLast(eye, rot);
        return;
    }
    hud::NoteCleanView(org, axis);
    if (g.applier->Replay(0, g.applier->MsSinceComputed() < kSameFrameMs, eye, rot)) return;
    if (g.lean) g.lean->Begin();
    const view::LeanQuery query = g.lean ? g.lean->Query() : view::LeanQuery{};
    g.applier->Compute(0, eye, rot, fov, HeldBy, query, g.aiming.empty() ? std::function<bool()>{} : std::function<bool()>(Aiming));
}

void PoseView(void* renderView) {
    const Layout& l = g.d->layout;
    const auto view = reinterpret_cast<std::uintptr_t>(renderView);
    const std::uintptr_t rv = view + static_cast<std::uintptr_t>(l.game);
    auto* org = reinterpret_cast<Vec3*>(rv + static_cast<std::uintptr_t>(l.vieworg));
    auto* axis = reinterpret_cast<Mat3*>(rv + static_cast<std::uintptr_t>(l.viewaxis));
    t_written.view = 0;

    const float rawFov = *reinterpret_cast<const float*>(rv + static_cast<std::uintptr_t>(l.fovY));
    const bool explicitProjection =
        l.explicitProjection >= 0 && *reinterpret_cast<const std::uint8_t*>(rv + static_cast<std::uintptr_t>(l.explicitProjection));
    // An explicit projection matrix means the angles are not what the frame
    // is drawn with, so there is no zoom to measure.
    const double fov = explicitProjection ? 0.0 : (l.fovRadians ? rawFov * kDegPerRad : rawFov);
    NoteFirstCalls(view, *org, *axis, fov);
    if (!Usable(*org, *axis)) return;

    const uht::Vec3 cleanEye = ToShared(*org, g.cmPerUnit);
    const uht::Rot cleanRot = AxisToRot(*axis);
    uht::Vec3 eye = cleanEye;
    uht::Rot rot = cleanRot;
    Pose(*org, *axis, fov, eye, rot);
    if (SamePose(eye, rot, cleanEye, cleanRot)) return;

    const Vec3 newOrg = FromShared(eye, g.cmPerUnit);
    const Mat3 newAxis = RotToAxis(rot);
    if (!Finite(newOrg) || !Orthonormal(newAxis)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) log::Line("view: the tracked view came out malformed and was not written");
        return;
    }
    t_written = {view, *org, *axis};
    *org = newOrg;
    *axis = newAxis;
}

// The view is posed, and what Setup will draw is noted for the held gun in
// one step, so a model drawn meanwhile never finds the view half noted.
void Pre(void* renderView) {
    PoseView(renderView);
    const auto view = reinterpret_cast<std::uintptr_t>(renderView);
    if (t_written.view != view) {
        weapon::NoteUnposed(view);
        return;
    }
    const Layout& l = g.d->layout;
    const std::uintptr_t rv = view + static_cast<std::uintptr_t>(l.game);
    weapon::NotePosed(view, t_written.origin, t_written.axis, *reinterpret_cast<const Vec3*>(rv + static_cast<std::uintptr_t>(l.vieworg)),
                      *reinterpret_cast<const Mat3*>(rv + static_cast<std::uintptr_t>(l.viewaxis)));
}

// The game's own view goes back, so a frame the engine renders without
// refilling it (a repeated present, a stall) does not start from the tracked
// view and compound the pose.
void Post(void* renderView) {
    const auto view = reinterpret_cast<std::uintptr_t>(renderView);
    if (t_written.view != view) return;
    const Layout& l = g.d->layout;
    const std::uintptr_t rv = view + static_cast<std::uintptr_t>(l.game);
    *reinterpret_cast<Vec3*>(rv + static_cast<std::uintptr_t>(l.vieworg)) = t_written.origin;
    *reinterpret_cast<Mat3*>(rv + static_cast<std::uintptr_t>(l.viewaxis)) = t_written.axis;
    t_written.view = 0;
}

// No C++ objects in this frame: __try/__finally cannot share a function with
// unwinding. __finally rather than a call after the trampoline: if Setup
// unwinds, the tracked view would stay in the game copy and the next frame
// would compose on top of it.
void __fastcall Detour(void* renderView, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    const SetupFn original = g_original.load(std::memory_order_acquire);
    if (!renderView) {
        original(renderView, a, b, c, d);
        return;
    }
    Pre(renderView);
    __try {
        original(renderView, a, b, c, d);
    } __finally {
        Post(renderView);
    }
}

LiveObject& ClassRoot(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const std::string& cls) {
    auto& slot = g.classes[cls];
    if (!slot) {
        Shape shape = ShapeOf(g_mem, map, d.types, cls);
        std::string members;
        for (const Shape::Member& m : shape.members)
            members += " " + m.name + (m.backPointers.empty() ? "" : " (with its owner)");
        log::Line("objects: %s is known by its vtable%s%s", cls.c_str(), members.empty() ? "" : " and", members.c_str());
        slot = std::make_unique<LiveObject>(g_mem, std::move(shape));
    }
    return *slot;
}

void NeedRoot(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const Path& path) {
    if (path.classRoot) ClassRoot(d, map, path.root);
    if (!path.classRoot && path.root == "client" && !d.clientGlobal)
        throw std::runtime_error("path '" + path.text + "': this build has no idClientGame to read from");
}

BoundPath BindPath(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const Path& path) {
    BoundPath b = Bind(path, d.types);
    FindVtables(b, g_mem, map);
    NeedRoot(d, map, path);
    return b;
}

BoundPath BindObjectPath(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const Path& path, const std::string& type) {
    BoundPath b = BindObject(path, d.types, type);
    FindVtables(b, g_mem, map);
    NeedRoot(d, map, path);
    return b;
}

// The live idGameLocal is the one in a level with a player in it; the
// engine keeps zeroed copies with the same vtable that report no level
// forever (wolfenstein-the-new-order-headtracking src/idtech/game_singletons.cpp).
// Once found it is kept through the menus, which take it out of ACTIVE
// without freeing it. Void has no playerEntities list to check; its one
// idGameLocal is rebuilt on every load (dishonored-2-headtracking
// Headstart's notes "Head tracking dead for seconds after a respawn").
std::unique_ptr<LiveObject> FindGame(const Discovery& d, const cameraunlock::memory::ModuleMap& map) {
    const Layout& l = d.layout;
    const auto players = [&l](std::uintptr_t game, std::int32_t& count) {
        if (l.players < 0) return count = 1, true;
        const std::uintptr_t at = game + static_cast<std::uintptr_t>(l.players);
        count = g_mem.Or0<std::int32_t>(at + static_cast<std::uintptr_t>(l.listNum));
        return count >= 0 && count <= kMaxPlayers && (count == 0) == (g_mem.Ptr(at + static_cast<std::uintptr_t>(l.listData)) == 0);
    };
    return std::make_unique<LiveObject>(
        g_mem, ShapeOf(g_mem, map, d.types, "idGameLocal"),
        [&l, players](std::uintptr_t game) {
            std::int32_t count = 0;
            return g_mem.Or0<std::int32_t>(game + static_cast<std::uintptr_t>(l.gamestate)) == l.gameStateActive &&
                   players(game, count) && count > 0;
        },
        [&l, players](std::uintptr_t game) {
            const std::int32_t state = g_mem.Or0<std::int32_t>(game + static_cast<std::uintptr_t>(l.gamestate));
            std::int32_t count = 0;
            return state >= 0 && state <= l.gameStateLast && players(game, count);
        });
}

void BindGates(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const profile::Profile& p) {
    for (const Gate& gate : p.gates) {
        BoundGate b{gate, BindPath(d, map, gate.path), {}, {}};
        for (const Path& u : gate.unless) b.unless.push_back(BindPath(d, map, u));
        for (const Path& u : gate.unlessAny) b.unlessAny.push_back(BindPath(d, map, u));
        g.gates.push_back(std::move(b));
    }
    if (p.ads)
        for (const Path& a : p.ads->aiming) g.aiming.push_back(BindPath(d, map, a));
}

void SetUpLeanCollision(const Discovery& d, const profile::Profile& p) {
    const Layout& l = d.layout;
    if (!p.collision.enabled) {
        log::Line("lean: the profile turns collision off");
        feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    } else if (!p.collision.mask) {
        log::Line("lean: the profile names no [collision] mask, so the lean is not kept out of walls");
        feature::Off("lean-collision", "no profile names a [collision] mask, so a lean can go through walls");
    } else if (d.worldLine) {
        g.lean = std::make_unique<LeanTrace>(d, *g.game, *p.collision.mask, p.collision.radiusCm, g.cmPerUnit);
        log::Line("lean: kept out of walls by a %.1f cm sphere of the level's line checks, flags 0x%x", p.collision.radiusCm,
                  *p.collision.mask);
        feature::On("lean-collision");
    } else if (!d.translation || !d.clientGlobal || l.entityNumber < 0 || l.players < 0) {
        const std::string lacks = !d.translation ? "a labelled Translation trace or a line check" + (d.translationWhy.empty() ? "" : " (" + d.translationWhy + ")")
                                  : !d.clientGlobal ? "a pointer to idClientGame and its clip"
                                  : l.entityNumber < 0 ? "idEntity.entityNumber" : "idGameLocal.playerEntities";
        log::Line("lean: this build lacks %s, so the lean is not kept out of walls", lacks.c_str());
        feature::Off("lean-collision", "this build lacks " + lacks + ", so a lean can go through walls");
    } else {
        g.lean = std::make_unique<LeanTrace>(d, *g.game, *p.collision.mask, p.collision.radiusCm, g.cmPerUnit);
        log::Line("lean: kept out of walls by a %.1f cm sphere of Translation casts, contents mask 0x%x", p.collision.radiusCm,
                  *p.collision.mask);
        feature::On("lean-collision");
    }
}

unsigned long long Rva(const cameraunlock::memory::ModuleMap& map, std::uintptr_t at) { return static_cast<unsigned long long>(at - map.base); }

void SetUpRig(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const profile::Rig& r) {
    rig::Setup setup;
    setup.origin = BindObject(r.origin, d.types, "idVec3");
    for (const BoundPath::Step& step : setup.origin.steps)
        if (step.deref) throw std::runtime_error("[ads] rig_origin '" + r.origin.text + "' is reached through a pointer; it has to be a member of " + r.origin.root);
    if (r.onlyWhile) setup.onlyWhile = BindPath(d, map, *r.onlyWhile);
    setup.onlyWhileEquals = r.onlyWhileEquals;
    std::int32_t at = setup.origin.leafOffset;
    for (const BoundPath::Step& step : setup.origin.steps) at += step.offset;
    setup.function = FunctionNaming(g_mem, map, code, r.function, static_cast<std::uint32_t>(at));
    const std::uintptr_t function = setup.function;
    if (!function) {
        log::Line("rig: no single function names \"%s\" and carries %s (+0x%x), so a lean across the sights eases out while they are up",
                  r.function.c_str(), r.origin.text.c_str(), at);
        return;
    }
    rig::Install(std::move(setup), *g.applier, g.cmPerUnit);
    log::Line("rig: hooked the function naming \"%s\" at RVA 0x%llx; while the sights are up the lean across the view moves %s",
              r.function.c_str(), Rva(map, function), r.origin.text.c_str());
}

// Whether idView's matrix is rebuilt from the tracked eye: the build has the
// rebuild and no marker projection to hook instead.
bool MatrixRebuilt(const Discovery& d) { return !d.markers.worldToScreen && d.viewMatrixUpdate; }

void SetUpMarkers(const Discovery& d, const cameraunlock::memory::ModuleMap& map) {
    if (d.markers.worldToScreen) {
        hud::InstallMarkerProjection(d, *g.applier, g.cmPerUnit);
        log::Line("markers: hooked the marker world-to-screen at RVA 0x%llx, screen-to-world at RVA 0x%llx and view origin/axis at RVA "
                  "0x%llx; world markers are projected for the tracked view",
                  Rva(map, d.markers.worldToScreen), Rva(map, d.markers.screenToWorld), Rva(map, d.markers.originAxis));
    } else if (MatrixRebuilt(d)) {
        hud::InstallMarkers(d, *g.applier, g.cmPerUnit);
        log::Line("markers: hooked idView's matrix rebuild at RVA 0x%llx", Rva(map, d.viewMatrixUpdate));
    } else {
        log::Line("markers: this build has no idView matrix rebuild, so world markers are projected from the game's own eye");
    }
}

void SetUpElementReticle(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const profile::Reticle& r) {
    hud::ElementSetup setup{FindElementReticle(g_mem, map, code, r.element), r.mask, r.distanceCm};
    if (!setup.element.update) {
        hold::Missing("crosshair", "no virtual of " + r.element + " centres the crosshair behind a latch");
    } else if (MatrixRebuilt(d)) {
        // The placement projects through idView's matrix and is handed a
        // point for the game's own view; a matrix rebuilt from the tracked
        // eye would turn it twice.
        hold::Missing("crosshair", "idView's matrix is rebuilt from the tracked eye in this build, which " + r.element +
                                       "'s placement projects through, so it cannot be used");
    } else {
        hud::InstallElementReticle(d, *g.game, *g.applier, g.cmPerUnit, setup);
        log::Line("reticle: hooked %s's update at RVA 0x%llx; while the view is tracked the crosshair is drawn over the aim's hit by "
                  "RVA 0x%llx, latch +0x%x",
                  r.element.c_str(), Rva(map, setup.element.update), Rva(map, setup.element.place), setup.element.latch);
        feature::On("crosshair");
    }
}

void SetUpSpriteReticle(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const profile::Profile& p) {
    const Layout& l = d.layout;
    if (!d.spriteRender || l.fovX < 0 || l.stateTx < 0 || !d.translation || !d.clientGlobal || l.entityNumber < 0 || l.players < 0) {
        const char* lacks = !d.spriteRender ? "the SWF sprite draw" : l.fovX < 0 ? "renderView_t.fov_x"
                            : l.stateTx < 0 ? "swfRenderState_t's matrix tx and ty" : "the aim trace";
        hold::Missing("crosshair", std::string("this build lacks ") + lacks);
        return;
    }
    const profile::Reticle& r = *p.reticle;
    hud::ReticleSetup setup;
    setup.sprite = BindObjectPath(d, map, r.sprite, "idSWFSpriteInstance");
    for (const Path& f : r.follow) setup.follow.push_back(BindObjectPath(d, map, f, "idSWFSpriteInstance"));
    setup.view = BindObjectPath(d, map, r.view, "renderView_t");
    setup.mask = r.mask;
    setup.distanceCm = r.distanceCm;
    hud::InstallReticle(d, *g.game, *g.applier, g.cmPerUnit, std::move(setup), &RootOf);
    log::Line("reticle: hooked the SWF sprite draw at RVA 0x%llx; %s is drawn where the aim lands, with %zu sprite%s around it",
              Rva(map, d.spriteRender), r.sprite.text.c_str(), r.follow.size(), r.follow.size() == 1 ? "" : "s");
    feature::On("crosshair");
    if (p.ads)
        log::Line(l.displayEntryAlpha >= 0 ? "marker: free look with a marker draws the crosshair the game hides with the sights up, over the aim"
                                           : "marker: the type tables have no sprite display list, so free look with a marker draws nothing");
}

void SetUpReticle(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const profile::Profile& p) {
    if (!p.reticle) {
        log::Line("reticle: the profile names no [reticle], so the crosshair stays at the middle of the screen");
        feature::Off("crosshair", "no profile names the crosshair");
    } else if (!p.reticle->element.empty()) {
        SetUpElementReticle(d, map, code, *p.reticle);
    } else {
        SetUpSpriteReticle(d, map, p);
    }
}

void ReportFeatures(const profile::Profile& p) {
    feature::Off("head", p.lacksHead ? *p.lacksHead : "the id Tech 5 backend does not turn the character's head");
    feature::Off("light-follow", p.lacksLight ? *p.lacksLight : "the id Tech 5 backend turns no light with the head");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (!g.aiming.empty()) feature::On("ads");
    else feature::Off("ads", uht::profile::AdsOff(p, "no profile says when the sights are up"));
    log::Line("gates: %s%s%zu from the profile%s", p.levelGate ? "level, " : "", p.pausedGate ? "paused, " : "", p.gates.size(),
              g.aiming.empty() ? "; no aim state" : "; sights up by the profile's aim state");
    if (!p.position.horizon) log::Line("position: the lean follows the full view, not the horizon");
}

}  // namespace

void Install(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, view::Trackers& trackers, profile::Profile profile) {
    g.d = &d;
    g.profile = std::move(profile);
    const profile::Profile& p = g.profile;
    g.cmPerUnit = 100.0 / p.unitsPerMetre;

    g.game = FindGame(d, map);
    if (p.pausedGate && d.layout.paused < 0) {
        g.profile.pausedGate = false;
        log::Line("gates: this build's idGameLocal has no gameIsPaused, so [gates] paused holds nothing; a profile gate has to");
    }
    BindGates(d, map, p);
    SetUpLeanCollision(d, p);

    g.applier = std::make_unique<view::PoseApplier>(trackers.Of(0));
    g.applier->SetZoomCompensation(p.zoom.enabled);
    g.applier->SetHorizonLean(p.position.horizon);
    cameraunlock::hooks::InitializeHooksOrThrow();
    if (p.rig) SetUpRig(d, map, code, *p.rig);
    SetUpMarkers(d, map);
    SetUpReticle(d, map, code, p);
    weapon::Install(d, map, g.cmPerUnit);
    ReportFeatures(p);

    StartSweeper();
    HookFunction(d.setup, reinterpret_cast<void*>(&Detour), g_original, "idRenderView::Setup");
    log::Line("view: hooked idRenderView::Setup; the pose applies once a level is being played");
}

}  // namespace uht::idt::view_hook
