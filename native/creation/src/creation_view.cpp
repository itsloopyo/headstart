// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_view.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include <cameraunlock/ads/deferred_rig_lean.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "aim_projection.h"
#include "creation_detour.h"
#include "creation_eyes.h"
#include "creation_follow.h"
#include "creation_head.h"
#include "creation_lean.h"
#include "creation_menus.h"
#include "creation_player.h"
#include "creation_rig.h"
#include "node_math.h"
#include "pose_applier.h"
#include <cameraunlock/memory/process_memory.h>
#include "sights.h"
#include "vr/headset.h"
#include "vr/standing.h"

namespace uht::creation::view {
namespace {

namespace log = cameraunlock::logging;

using UpdateFn = void (*)(void*, void*, void*, void*);

struct Globals {
    Discovery d;
    cameraunlock::memory::ModuleMap map;
    profile::Profile profile;
    std::unique_ptr<uht::view::PoseApplier> applier;
    UpdateFn original = nullptr;

    // The NiCamera last written, its camera root, the game's own local beside
    // it, and the raw local bytes as the write left them.
    std::uintptr_t node = 0;
    std::uintptr_t root = 0;
    Transform own{};
    std::uint8_t written[0x40] = {};
    bool haveWritten = false;

    std::unordered_map<std::uintptr_t, std::string> classOfVtable;
    std::string loggedState;
    ULONGLONG cursorCheckedAt = 0;
    std::string cursorHeld;
    bool loggedFirst = false;
    // Starfield: the scene graph builds the NiCamera's world from its local
    // before anything reads it, and the renderer's threads put the clean world
    // back, so the frame writes the local alone (a world written here would
    // race that restore; starfield-headtracking src/hooks/camera_hook.cpp).
    bool localOnly = false;
    // The [ads] aiming test; none when the game has none.
    sights::Test sights;
    // The axis order came from the profile while the camera root sat at
    // identity (Discovery::fromProfile) and no frame has shown it yet; once
    // one shows the other order, the view is out for good.
    std::atomic<bool> checkOrder{false};
    bool orderWrong = false;
    // Fallout 4: the first-person skeleton carries the lean across the aim
    // with the sights up (creation_rig.h). The share decided at this frame's
    // camera goes on the skeleton before the next frame's camera update, and
    // the camera makes up the difference, so the eye is always the clean eye
    // plus the whole lean.
    bool rigOn = false;
    cameraunlock::ads::DeferredRigLean rig;
    std::uintptr_t rigRoot = 0;  // the skeleton carried this frame, 0 for none
    cameraunlock::math::Vec3 loggedRig;  // the share last logged

    // The player inside the game with a VR headset on.
    std::optional<cameraunlock::unreal::FQuat4d> body;  // which way they last stood
    // The game's own edges of its frustum while the panel's are on the NiCamera, and those.
    std::optional<std::pair<std::array<float, 4>, std::array<float, 4>>> ownEdges;
    std::uintptr_t edgesOf = 0;
    headset::FlatFor flatFor;
    vr::Zoom zoom;
    double mostTimes = 1;  // that the scope which is up has magnified, or 1
    struct OffWalls {
        cameraunlock::camera::LeanClamp clamp;
        double atMs = 0;
    } standingLean, standingRise;
};

Globals* g = nullptr;
// Whether the lean is kept out of walls (KeepLeanOutOfWalls).
std::atomic<bool> g_leanQuery{false};
// g->node for threads that do not take the camera lock.
std::atomic<std::uintptr_t> g_node{0};
const cameraunlock::memory::ProcessMemory g_mem;
// Counts the frames placed; the clean restore acts once for each.
std::atomic<std::uint32_t> g_frame{0};
std::atomic<std::uint32_t> g_restored{0};

SRWLOCK g_shotLock = SRWLOCK_INIT;
Shot g_shot;
// Held over the frame's write and over a clean swap; a swap may run inside
// the game's update on the same thread.
std::recursive_mutex g_cameraLock;
// The outermost clean swap in place, whose saved world is the one the
// NiCamera's worldToCam was built for; under g_cameraLock.
const CleanSwap* g_swap = nullptr;

// The last frames' views beside their clean cameras, kept under g_shotLock.
ship::FramePairs<32> g_pairs;

// The locals the last frames wrote, beside the game's own, kept under
// g_shotLock: the renderer takes the camera in a submission later in the frame,
// after the camera root may have moved on (OwnLocalOf).
struct Written {
    std::uintptr_t node = 0;
    std::uint8_t raw[0x40] = {};
    Transform own{};
};
std::array<Written, 32> g_written{};
std::size_t g_nextWritten = 0;

void Publish(const Shot& s) {
    AcquireSRWLockExclusive(&g_shotLock);
    g_shot = s;
    if (s.valid)
        g_pairs.Add(ship::Pair{s.view, s.clean});
    else
        g_pairs.Clear();
    ReleaseSRWLockExclusive(&g_shotLock);
}

// The class of `obj`, read once per vtable; empty for none. The reference stays
// valid, since the map never drops an entry.
const std::string& ClassName(std::uintptr_t obj) {
    static const std::string kNone;
    const std::uintptr_t vtable = g_mem.Ptr(obj);
    if (!vtable) return kNone;
    auto it = g->classOfVtable.find(vtable);
    if (it == g->classOfVtable.end()) it = g->classOfVtable.emplace(vtable, ClassOf(g_mem, g->map, obj)).first;
    return it->second;
}

// The game not in front, or its cursor up and free to leave the window: a
// menu, the console, the map, a loading screen
// (skyrim-special-edition-headtracking src/game/game_state.cpp:28-60,
// starfield-headtracking src/game/game_state.cpp:16-50). Asked every 100 ms.
const std::string& CursorHeld() {
    const ULONGLONG now = GetTickCount64();
    if (now - g->cursorCheckedAt < 100) return g->cursorHeld;
    g->cursorCheckedAt = now;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid != GetCurrentProcessId()) {
        g->cursorHeld = "the game is not the foreground window";
        return g->cursorHeld;
    }
    CURSORINFO info{sizeof(info)};
    const bool shown = GetCursorInfo(&info) && (info.flags & CURSOR_SHOWING);
    RECT clip{};
    GetClipCursor(&clip);
    const bool clipped = clip.left > GetSystemMetrics(SM_XVIRTUALSCREEN) || clip.top > GetSystemMetrics(SM_YVIRTUALSCREEN) ||
                         clip.right - clip.left < GetSystemMetrics(SM_CXVIRTUALSCREEN) ||
                         clip.bottom - clip.top < GetSystemMetrics(SM_CYVIRTUALSCREEN);
    g->cursorHeld = shown && !clipped ? "the cursor is up (a menu)" : "";
    return g->cursorHeld;
}

std::string HeldBy(std::uintptr_t camera) {
    if (g->profile.cursorGate && !CursorHeld().empty()) return CursorHeld();
    if (std::string menu = menus::HeldBy(); !menu.empty()) return menu;
    // Without the aiming test there are no stock sights to give, so a
    // stock_sights menu holds the pose as any menu does.
    if (!g->sights.Known())
        if (const std::string_view stock = menus::StockSights(); !stock.empty()) return std::string(stock);
    const std::size_t stateAt = g->d.layout.cameraState;
    if (!stateAt && !g->profile.gates.empty()) return "the camera's state was not found, so the gates cannot be read";
    static const std::string kNoState;
    const std::string& state = stateAt ? ClassName(g_mem.Ptr(camera + stateAt)) : kNoState;
    if (state != g->loggedState) {
        g->loggedState = state;
        log::Line("view: camera state is %s", state.empty() ? "(none)" : state.c_str());
    }
    for (const auto& gate : g->profile.gates) {
        bool listed = false;
        for (const std::string& c : gate.require.empty() ? gate.forbid : gate.require) listed = listed || c == state;
        if (!(gate.require.empty() ? listed : !listed)) continue;
        // No camera state to read is a load or no player yet, never a cutscene, so it keeps its hold.
        if (state.empty() || !::uht::profile::CutsceneLifted(gate)) return gate.reason + " (" + (state.empty() ? "no state" : state) + ")";
    }
    return {};
}

bool SightsUp() { return sights::Up(g_mem, g->sights, g->sights.gunStateAt ? player::Current() : 0); }

// A stock_sights menu up (a scope's overlay) is the sights up, whatever the
// gun state reads while it is.
bool AimingNow() { return SightsUp() || !menus::StockSights().empty(); }

const char* OrderName(Orientation o) { return o == Orientation::AxesInColumns ? "columns" : "rows"; }

// The profile's axis order against the first world the game composed itself
// from a local this hook wrote, under a root that does not commute with it.
// `ours` is the world this hook last left on the NiCamera: a world still
// holding it was not composed since, and shows nothing. Under the camera lock.
void CheckOrder(const Transform& ours) {
    if (!g->checkOrder.load() || !g->node || !g->root || !g->haveWritten) return;
    const Layout& L = g->d.layout;
    std::uint8_t raw[0x40];
    const std::size_t n = L.transformSize;
    Transform parent{}, local{}, world{};
    if (!g_mem.Read(g->node + L.local, raw, n) || std::memcmp(raw, g->written, n) != 0 ||
        !ReadTransform(g_mem, g->root + L.world, L.storage, parent) || !ReadTransform(g_mem, g->node + L.local, L.storage, local) ||
        !ReadTransform(g_mem, g->node + L.world, L.storage, world))
        return;
    // Only a clear head turn tells: with the written local near the game's
    // own, a world this hook composed in the profile's order (a clean restore
    // the scene graph has not composed over) would agree with that order.
    double moved = 0, turned = 0;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            moved = (std::max)(moved, std::abs(world.rot[r][c] - ours.rot[r][c]));
            turned = (std::max)(turned, std::abs(local.rot[r][c] - g->own.rot[r][c]));
        }
    if (moved < 1e-6 || turned < 5e-2) return;
    const OrderSeen seen = SeeOrder(parent.rot, local.rot, world.rot);
    if (seen == OrderSeen::CannotTell) return;
    const Orientation o = seen == OrderSeen::Columns ? Orientation::AxesInColumns : Orientation::AxesInRows;
    g->checkOrder.store(false);
    if (o == g->d.orientation) {
        log::Line("view: the camera root turned and the camera composes with its axes as %s, as the profile's [scene] says",
                  OrderName(o));
        return;
    }
    log::Line("view: the camera root turned and the camera composes with its axes as %s, not as %s as the profile's [scene] says, "
              "so the view is taken out: the profile's axes are wrong for this build",
              OrderName(o), OrderName(g->d.orientation));
    g->orderWrong = true;
    if (!WriteTransform(g->node + L.local, g->own, L.storage))
        log::Line("view: the game's own camera local could not be put back");
    g->haveWritten = false;
    Publish(Shot{});
}

// How far the head may be from the clean eye, out of the walls.
cameraunlock::unreal::FVector OutOfWalls(Globals::OffWalls& hold, double skinCm, const cameraunlock::unreal::FVector& from,
                                         const cameraunlock::unreal::FVector& lean, const uht::view::LeanQuery& query) {
    constexpr double kGapMs = 250, kMostMs = 100;
    const double now = static_cast<double>(uht::view::SteadyNowUs()) / 1000, gap = now - std::exchange(hold.atMs, now);
    if (gap > kGapMs) hold.clamp.Reset();
    if (!query.query || !uht::view::CollisionEnabled()) return lean;
    hold.clamp.SetSettings({static_cast<float>(skinCm), uht::view::CollisionReleaseSmoothing()});
    const cameraunlock::math::Vec3 allowed =
        hold.clamp.Apply({static_cast<float>(from.X), static_cast<float>(from.Y), static_cast<float>(from.Z)},
                         {static_cast<float>(lean.X), static_cast<float>(lean.Y), static_cast<float>(lean.Z)},
                         static_cast<float>(std::min(gap, kMostMs) / 1000), query.query, query.context);
    return {allowed.x, allowed.y, allowed.z};
}

// How many times the scope that the player looks through magnifies, or 1. `fov` is the game's own, across.
double Magnifies(double fov, bool through) {
    const double times = g->zoom.Update(fov, through, SightsUp(), static_cast<double>(uht::view::SteadyNowUs()) / 1000);
    if (times > 1 && g->mostTimes == 1)
        log::Line("vr: the player looks through a scope: the game's view is %.1f degrees, and %.1f without the zoom", fov, g->zoom.Unzoomed());
    if (times == 1 && g->mostTimes > 1) log::Line("vr: the scope is down, after magnifying %.1f times at most", g->mostTimes);
    g->mostTimes = times > 1 ? std::max(g->mostTimes, times) : 1;
    return times;
}

// The frame of a player who stands inside the game, whose clean eye is at `eye` and aims along `rot`. Both come back as
// where the head is and faces.
ThroughPanel StandIn(const vr::View& lenses, const Transform& clean, const uht::view::LeanQuery& query, double times, Vec3& eye, Rot& rot) {
    namespace cu = cameraunlock::unreal;
    constexpr double kCm = 100;
    const Orientation o = g->d.orientation;
    const double units = g->d.layout.unitsPerMetre;
    const cu::FVector from{eye.x, eye.y, eye.z};
    const cu::FRotator faces{rot.pitch, rot.yaw, rot.roll};
    const cu::FQuat4d base = headset::Base(faces, vr::AimLimitsOf(lenses), g->body);
    g->body = base;
    const cu::FVector off = headset::FromClean(
        from, headset::Rise(lenses, base, kCm), headset::Lean(lenses, base, kCm),
        [&](const cu::FVector& at, const cu::FVector& way) { return OutOfWalls(g->standingRise, headset::kRiseSkinCm, at, way, query); },
        [&](const cu::FVector& at, const cu::FVector& way) { return OutOfWalls(g->standingLean, 0, at, way, query); });
    const headset::Place head = headset::Head(lenses, base, from, off);
    const auto placed = [&](const headset::Place& place) {
        const cu::FRotator r = cu::QuatToRotator(place.turn);
        Transform t = clean;
        FromShared({place.at.X, place.at.Y, place.at.Z}, {r.Pitch, r.Yaw, r.Roll}, o, units, t);
        return t;
    };
    const auto edges = [](const vr::Edges& e) { return std::array<float, 4>{e.left, e.right, e.up, e.down}; };
    eyes::Standing s;
    s.clean = clean;
    s.from = from;
    s.turn = cu::QuatFromEulerDeg(faces.Pitch, faces.Yaw, faces.Roll);
    s.way = cu::QuatRotateVec(s.turn, {1, 0, 0});
    s.head = head.at;
    s.times = times;
    for (std::size_t i = 0; i < 2; ++i) {
        s.places[i] = headset::EyeOf(lenses, i, head, kCm);
        s.eyes[i] = {placed(s.places[i]), edges(headset::EdgesOf(lenses.eyes[i].fov))};
    }
    eyes::Stand(s);

    const auto& panel = lenses.panel;
    const cu::FRotator turned = cu::QuatToRotator(head.turn);
    g->applier->Stand(headset::HeadOff(turned, faces), headset::kInside);
    eye = {head.at.X, head.at.Y, head.at.Z};
    rot = {turned.Pitch, turned.Yaw, turned.Roll};
    return {placed({head.at, cu::QuatMul(base, headset::Turn(panel))}),
            edges(vr::EdgesOfHud(vr::FromPanel(lenses, panel), static_cast<float>(eyes::Shape())))};
}

// The game's own edges back on the camera the panel's were put on, unless the game has set others since.
void OwnEdgesBack() {
    if (!g->ownEdges) return;
    const std::uintptr_t at = g->edgesOf + g->d.layout.frustum;
    if (std::array<float, 4> edges; g_mem.Read(at, edges.data(), sizeof edges) && edges == g->ownEdges->second)
        cameraunlock::memory::SafeWriteBytes(at, g->ownEdges->first.data(), sizeof edges);
    g->ownEdges.reset();
}

// The game looks its HUD's marks up by the NiCamera while no eye is being drawn, and the player sees them through the panel, or in
// a flat view that has all of the window's width. False when they did not write.
bool HudsEdges(std::uintptr_t node, const std::optional<ThroughPanel>& panel) {
    const std::uintptr_t at = node + g->d.layout.frustum;
    std::array<float, 4> edges;
    if (!g->d.layout.frustum || !g_mem.Read(at, edges.data(), sizeof edges)) return true;
    const auto shown = panel ? std::optional(panel->edges) : eyes::WindowsEdges(edges);
    if (!shown) return true;
    g->ownEdges.emplace(edges, *shown), g->edgesOf = node;
    return cameraunlock::memory::SafeWriteBytes(at, shown->data(), sizeof *shown);
}

void Apply(std::uintptr_t camera) {
    if (g->orderWrong) return;
    const Layout& L = g->d.layout;
    const Orientation o = g->d.orientation;
    const std::uintptr_t root = g_mem.Ptr(camera + L.cameraRoot);
    const std::uintptr_t children = cameraunlock::memory::PlausiblePtr(root) ? g_mem.Ptr(root + L.children) : 0;
    const std::uintptr_t node = cameraunlock::memory::PlausiblePtr(children) ? g_mem.Ptr(children) : 0;
    if (!cameraunlock::memory::PlausiblePtr(node) || g_mem.Ptr(node) != g->d.niCameraVtable) {
        g->node = 0;
        g_node.store(0);
        g->haveWritten = false;
        Publish(Shot{});
        return;
    }
    if (node != g->node) {
        g->node = node;
        g_node.store(node);
        g->haveWritten = false;
    }
    g->root = root;

    Transform parent{}, local{};
    std::uint8_t raw[0x40];
    const std::size_t n = L.transformSize;
    if (!ReadTransform(g_mem, root + L.world, L.storage, parent) || !ReadTransform(g_mem, node + L.local, L.storage, local) ||
        !g_mem.Read(node + L.local, raw, n)) {
        Publish(Shot{});
        return;
    }
    // A local still holding what was written last frame is ours; anything
    // else is the game's own, placed since.
    if (!g->haveWritten || std::memcmp(raw, g->written, n) != 0) g->own = local;

    OwnEdgesBack();

    const Transform clean = Compose(parent, g->own, o);
    const float right = L.frustum ? g_mem.Or0<float>(node + L.frustumRight) : 0.0f;
    const float top = L.frustum ? g_mem.Or0<float>(node + L.frustumTop) : 0.0f;
    const double fov = right > 0 && std::isfinite(right) ? 2.0 * std::atan(right) * 180.0 / 3.14159265358979323846 : 0.0;

    // The game placed the camera at the eye the first-person skeleton held,
    // which carries what the rig put on it this frame.
    Transform eyeClean = clean;
    const cameraunlock::math::Vec3 carried = g->rigOn ? g->rig.Applied() : cameraunlock::math::Vec3();
    eyeClean.t[0] -= carried.x;
    eyeClean.t[1] -= carried.y;
    eyeClean.t[2] -= carried.z;
    Vec3 eye{};
    Rot rot{};
    ToShared(eyeClean, o, L.unitsPerMetre, eye, rot);
    // The applier judges walls from the view it is given less last frame's rig
    // share, so it is given that share on the clean eye; it hands back the
    // camera's share alone, and the rig's (RigOffset) goes back on below.
    const Vec3 hadRig = g->rigOn ? g->applier->RigOffset() : Vec3{};
    eye = {eye.x + hadRig.x, eye.y + hadRig.y, eye.z + hadRig.z};
    // Read once, so the pose and the rig's split see the same overlay this frame.
    const std::string_view stock = g->sights.Known() ? menus::StockSights() : std::string_view{};
    std::function<bool()> aiming;
    if (g->sights.Known()) {
        aiming = [stock] { return !stock.empty() || SightsUp(); };
        g->applier->SetStockSights(stock);
    }
    // The query is handed the NiCamera, whose near plane it keeps clear of.
    const uht::view::LeanQuery lean =
        g_leanQuery.load(std::memory_order_acquire) ? uht::view::LeanQuery{&lean::Query, reinterpret_cast<void*>(node)} : uht::view::LeanQuery{};
    const vr::View* const lenses = eyes::FrameBegins();
    std::optional<std::string> held;
    std::optional<ThroughPanel> panel;
    if (eyes::HeadsetUp()) held = HeldBy(camera);
    if (held && held->empty() && !uht::view::StoppedForAntiCheat()) {
        // The headset has the player's head, so a flat frame in it takes no pose.
        held = g->flatFor.Tell(!lenses, GetTickCount64()) ? headset::kInsideFlat : headset::kInside;
        if (lenses && L.frustum) {
            eye = {eye.x - hadRig.x, eye.y - hadRig.y, eye.z - hadRig.z};
            panel = StandIn(*lenses, eyeClean, lean, Magnifies(fov, !stock.empty()), eye, rot);
        }
    }
    if (!panel) {
        g->body.reset();
        g->applier->Compute(node, eye, rot, fov, [&held, camera] { return held ? *held : HeldBy(camera); }, lean, aiming);
        const Vec3 rigNow = g->rigOn ? g->applier->RigOffset() : Vec3{};
        eye = {eye.x - hadRig.x + rigNow.x, eye.y - hadRig.y + rigNow.y, eye.z - hadRig.z + rigNow.z};
    }

    Transform world = clean;
    FromShared(eye, rot, o, L.unitsPerMetre, world);
    if (g->rigOn && panel) g->rig.Stop();
    if (g->rigOn && !panel) {
        pose::HeadPose head;
        if (!g->applier->Last(head)) {
            g->rig.Stop();
        } else {
            // The whole lean, both shares, is split again by the first-person
            // skeleton's own hand-over, after the fleet mod's rig_lean.h.
            const cameraunlock::math::Vec3 whole(static_cast<float>(world.t[0] - eyeClean.t[0]), static_cast<float>(world.t[1] - eyeClean.t[1]),
                                                 static_cast<float>(world.t[2] - eyeClean.t[2]));
            double f[3];
            Axis(eyeClean.rot, o, 0, f);
            const bool up = !stock.empty() || SightsUp();
            const bool freeLook = cameraunlock::ads::IsFreeLook(g->applier->Mode());
            g->rig.Split(whole, cameraunlock::math::Vec3(static_cast<float>(f[0]), static_cast<float>(f[1]), static_cast<float>(f[2])), up,
                         freeLook, g->rigRoot != 0, GetTickCount64());
            if (std::fabs(carried.x - g->loggedRig.x) + std::fabs(carried.y - g->loggedRig.y) + std::fabs(carried.z - g->loggedRig.z) > 2.0f) {
                g->loggedRig = carried;
                log::Line("rig: the first-person skeleton carries %.2f %.2f %.2f units of the lean", carried.x, carried.y, carried.z);
            }
        }
    }
    const Transform& placed = panel ? panel->at : world;
    const Transform newLocal = LocalFor(parent, placed, o);
    Transform writeLocal = g->own;
    std::memcpy(writeLocal.rot, newLocal.rot, sizeof(newLocal.rot));
    std::memcpy(writeLocal.t, newLocal.t, sizeof(newLocal.t));
    // The local is written and kept under one lock, so a submission on the
    // render thread never reads a local whose own is not kept yet.
    AcquireSRWLockExclusive(&g_shotLock);
    if ((!g->localOnly && !WriteTransform(node + L.world, placed, L.storage)) ||
        !HudsEdges(node, panel) || !WriteTransform(node + L.local, writeLocal, L.storage) || !g_mem.Read(node + L.local, g->written, n)) {
        ReleaseSRWLockExclusive(&g_shotLock);
        g->haveWritten = false;
        Publish(Shot{});
        return;
    }
    Written& w = g_written[g_nextWritten];
    g_nextWritten = (g_nextWritten + 1) % g_written.size();
    w.node = node;
    std::memcpy(w.raw, g->written, n);
    w.own = g->own;
    ReleaseSRWLockExclusive(&g_shotLock);
    g->haveWritten = true;
    Publish(Shot{true, clean, world, o, right, top, panel});
    g_frame.fetch_add(1);
    follow::Carry(clean, world);
    head::Turn(clean, world);
    if (!g->loggedFirst) {
        g->loggedFirst = true;
        log::Line("view: first frame on NiCamera 0x%llx, eye %.1f %.1f %.1f cm, view %.1f %.1f %.1f, %.1f degrees across",
                  static_cast<unsigned long long>(node), eye.x, eye.y, eye.z, rot.pitch, rot.yaw, rot.roll, fov);
    }
}

// A sphere's screen bounds through a camera (camera, sphere, two outputs). Its
// only call sites are two in the auto-aim solver (Steam 1.16.244.0: 0x2BE3AC0,
// called from 0x1A7BA40), which runs after the scene graph has composed the
// world from the posed local. The first call after a camera update puts the
// clean world back on the NiCamera, so what aims later in the frame reads the
// mouse's camera; a frame whose solver reaches no candidate keeps the posed
// world until the next camera update.
using BoundsFn = std::uint64_t (*)(void*, void*, void*, void*);
BoundsFn g_bounds = nullptr;

std::uint64_t BoundsDetour(void* camera, void* sphere, void* outMin, void* outMax) {
    const std::uint32_t frame = g_frame.load(std::memory_order_relaxed);
    if (frame != g_restored.load(std::memory_order_relaxed)) {
        std::lock_guard<std::recursive_mutex> lock(g_cameraLock);
        const Shot shot = LastShot();
        // The scene graph has composed the world from the local the frame
        // wrote, and the restore below has not yet put the clean one back.
        if (shot.valid) CheckOrder(shot.clean);
        if (shot.valid && !g->orderWrong && g->node && WriteTransform(g->node + g->d.layout.world, shot.clean, g->d.layout.storage))
            g_restored.store(frame, std::memory_order_relaxed);
    }
    return g_bounds(camera, sphere, outMin, outMax);
}

// Copies the NiCamera's world into the camera the stars are drawn through. It
// runs at the start of the frame, while the NiCamera holds the clean restore,
// so it is handed the view for the call.
using SkyFn = void (*)(std::uintptr_t, std::uintptr_t);
SkyFn g_sky = nullptr;
bool g_loggedSky = false;

void SkyDetour(std::uintptr_t sky, std::uintptr_t camera) {
    std::lock_guard<std::recursive_mutex> lock(g_cameraLock);
    const Shot shot = LastShot();
    const Layout& L = g->d.layout;
    Transform held{};
    bool clean = shot.valid && camera && camera == g->node && ReadTransform(g_mem, camera + L.world, L.storage, held);
    for (int r = 0; r < 3 && clean; ++r)
        for (int c = 0; c < 3; ++c) clean = clean && std::abs(held.rot[r][c] - shot.clean.rot[r][c]) < 1e-5;
    if (!clean || !WriteTransform(camera + L.world, shot.view, L.storage)) {
        g_sky(sky, camera);
        return;
    }
    g_sky(sky, camera);
    if (!WriteTransform(camera + L.world, shot.clean, L.storage))
        log::Line("view: the clean camera could not be put back after the sky camera's update");
    if (!g_loggedSky) {
        g_loggedSky = true;
        log::Line("view: the sky camera took the head's view");
    }
}

void Detour(void* self, void* a, void* b, void* c) {
    const auto camera = reinterpret_cast<std::uintptr_t>(self);
    const bool player = g_mem.Ptr(camera) == g->d.playerCameraVtable;
    // Where the frame writes the world itself, the scene graph has composed
    // it again from the written local by the next update; where the frame
    // writes the local alone, the auto-aim solver's first projection puts the clean
    // world back (above).
    if (player && !g->localOnly && g->checkOrder.load()) {
        std::lock_guard<std::recursive_mutex> lock(g_cameraLock);
        const Shot shot = LastShot();
        if (shot.valid) CheckOrder(shot.view);
    }
    // The first-person camera reads its eye from the skeleton in this update,
    // so last frame's rig share goes on before it. The game's own update runs
    // outside the camera lock, which BoundsDetour takes.
    if (player && g->rigOn) {
        std::lock_guard<std::recursive_mutex> lock(g_cameraLock);
        const std::size_t stateAt = g->d.layout.cameraState;
        static const std::string kNoState;
        const std::string& state = stateAt ? ClassName(g_mem.Ptr(camera + stateAt)) : kNoState;
        g->rigRoot = rig::Root(creation::player::Current(), state);  // the namespace, not the bool above
        const cameraunlock::math::Vec3 share = g->rig.TakeRig(g->rigRoot != 0);
        const double world[3] = {share.x, share.y, share.z};
        // A skeleton left as it was carries nothing: the eye the camera reads
        // holds no share, and the lean eases out with the sights this frame.
        if (!rig::Carry(g->rigRoot, world)) {
            g->rigRoot = 0;
            g->rig.Stop();
        }
        // Only a skeleton that carries the lean takes it off the eye; without
        // one (third person, a failed check) the lean eases out with the
        // sights as it does with no rig at all.
        g->applier->SetAdsRig(g->rigRoot != 0);
    }
    g->original(self, a, b, c);
    if (!player) return;
    std::lock_guard<std::recursive_mutex> lock(g_cameraLock);
    Apply(camera);
}

}  // namespace

bool Aiming() { return g && g->sights.Known() && AimingNow(); }

float MarkerOpacity() { return g ? g->applier->MarkerOpacity() : 0.0f; }

bool WriteTransform(std::uintptr_t at, const Transform& t, Storage s) {
    const std::size_t stride = RowStride(s);
    for (int r = 0; r < 3; ++r) {
        const float row[3] = {static_cast<float>(t.rot[r][0]), static_cast<float>(t.rot[r][1]),
                              static_cast<float>(t.rot[r][2])};
        if (!cameraunlock::memory::SafeWriteBytes(at + r * stride, row, sizeof(row))) return false;
    }
    const float tr[3] = {static_cast<float>(t.t[0]), static_cast<float>(t.t[1]), static_cast<float>(t.t[2])};
    return cameraunlock::memory::SafeWriteBytes(at + TranslateAt(s), tr, sizeof(tr));
}

void DropPose(const char* menu) {
    std::lock_guard<std::recursive_mutex> lock(g_cameraLock);
    const Shot shot = LastShot();
    if (!g || !g->node || !shot.valid) return;
    const Layout& L = g->d.layout;
    OwnEdgesBack();
    const bool done = WriteTransform(g->node + L.world, shot.clean, L.storage) && WriteTransform(g->node + L.local, g->own, L.storage);
    if (!HudsEdges(g->node, std::nullopt)) log::Line("view: the window's edges did not write for %s", menu);
    g->haveWritten = false;
    Publish(Shot{true, shot.clean, shot.clean, shot.orientation, shot.right, shot.top});
    follow::Carry(shot.clean, shot.clean);
    head::Turn(shot.clean, shot.clean);
    log::Line("view: %s stops the game, %s", menu, done ? "the clean camera is back on at once" : "the clean camera did not write");
}

bool EdgesAreSet(std::uintptr_t node) {
    if (!menus::Frozen() || node != g_node.load()) return false;
    // This may be a thread that something which holds the lock waits for. The game sets them again in the next frame.
    const std::unique_lock<std::recursive_mutex> lock(g_cameraLock, std::try_to_lock);
    if (!lock) return false;
    std::array<float, 4> edges;
    if (!g->d.layout.frustum || !g_mem.Read(node + g->d.layout.frustum, edges.data(), sizeof edges)) return false;
    const auto windows = eyes::WindowsEdges(edges);
    if (windows && std::ranges::equal(*windows, edges, [](float a, float b) { return std::fabs(a - b) <= 1e-4f * std::fabs(a); })) return false;
    g->ownEdges.reset();
    return HudsEdges(node, std::nullopt) && g->ownEdges;
}

ship::Match MatchOf(const double rot[3][3]) {
    AcquireSRWLockShared(&g_shotLock);
    const ship::Match m = g_pairs.Nearest(rot);
    ReleaseSRWLockShared(&g_shotLock);
    return m;
}

std::uintptr_t Node() {
    const std::uintptr_t node = g_node.load();
    // The game may have let it go since the last frame.
    return node && g_mem.Ptr(node) == g->d.niCameraVtable ? node : 0;
}

bool OwnLocalOf(std::uintptr_t node, Transform& own, Transform& written) {
    const Layout& L = g->d.layout;
    const std::size_t n = L.transformSize;
    std::uint8_t raw[0x40];
    if (!g_mem.Read(node + L.local, raw, n) || !ReadTransform(g_mem, reinterpret_cast<std::uintptr_t>(raw), L.storage, written))
        return false;
    bool found = false;
    AcquireSRWLockShared(&g_shotLock);
    for (std::size_t age = 1; age <= g_written.size() && !found; ++age) {
        const Written& w = g_written[(g_nextWritten + g_written.size() - age) % g_written.size()];
        if (w.node == node && std::memcmp(w.raw, raw, n) == 0) {
            own = w.own;
            found = true;
        }
    }
    ReleaseSRWLockShared(&g_shotLock);
    return found;
}

void KeepLeanOutOfWalls() { g_leanQuery.store(true, std::memory_order_release); }

Shot LastShot() {
    AcquireSRWLockShared(&g_shotLock);
    const Shot s = g_shot;
    ReleaseSRWLockShared(&g_shotLock);
    return s;
}

void BeginClean(CleanSwap& s) {
    g_cameraLock.lock();
    s.node = 0;
    const Shot shot = LastShot();
    if (!shot.valid || !g->node) return;
    const Layout& L = g->d.layout;
    if (!g_mem.Read(g->node + L.world, s.saved, L.transformSize)) return;
    if (WriteTransform(g->node + L.world, shot.clean, L.storage)) {
        s.node = g->node;
        if (!g_swap) g_swap = &s;
    } else cameraunlock::memory::SafeWriteBytes(g->node + L.world, s.saved, L.transformSize);
}

void EndClean(const CleanSwap& s) {
    if (g_swap == &s) g_swap = nullptr;
    if (s.node) cameraunlock::memory::SafeWriteBytes(s.node + g->d.layout.world, s.saved, g->d.layout.transformSize);
    g_cameraLock.unlock();
}

bool CleanCopy(std::uintptr_t camera, std::uint8_t* out, std::size_t bytes) {
    std::lock_guard<std::recursive_mutex> lock(g_cameraLock);
    const Layout& L = g->d.layout;
    if (!L.worldToCam || camera != g->node || bytes < L.worldToCam + 0x40 || bytes < L.world + L.transformSize)
        return false;
    const Shot shot = LastShot();
    if (!shot.valid || !g_mem.Read(camera, out, bytes)) return false;
    const std::uint8_t* builtFor = g_swap && g_swap->node == camera ? g_swap->saved : out + L.world;
    Transform from{};
    if (!ReadTransform(g_mem, reinterpret_cast<std::uintptr_t>(builtFor), L.storage, from)) return false;
    float in[4][4], rebased[4][4];
    std::memcpy(in, out + L.worldToCam, sizeof(in));
    RebaseWorldToCam(in, from, shot.clean, shot.orientation, rebased);
    std::memcpy(out + L.worldToCam, rebased, sizeof(rebased));
    return WriteTransform(reinterpret_cast<std::uintptr_t>(out) + L.world, shot.clean, L.storage);
}

void Install(const Discovery& discovery, const cameraunlock::memory::ModuleMap& map, uht::view::Trackers& trackers, const Config& config,
             profile::Profile gameProfile, std::uintptr_t cleanFrom, std::uintptr_t skyCamera, const sights::Test& sights, bool rig) {
    g = new Globals{discovery, map, std::move(gameProfile)};
    g->sights = sights;
    g->rigOn = rig && sights.Known();
    g->localOnly = cleanFrom != 0;
    g->checkOrder.store(discovery.fromProfile);
    g->applier = std::make_unique<uht::view::PoseApplier>(trackers.Of(0));
    g->applier->SetZoomCompensation(g->profile.zoom.enabled);
    g->applier->SetHorizonLean(g->profile.position.horizon);
    if (g->rigOn) {
        // The hand-over is set each frame from whether the skeleton carries
        // the lean (Detour).
        // In every mode but stock sights the lean along the aim stays on the
        // camera, since it keeps the eye on the sight line; no eye relief was
        // measured, so no stop short of the sights (the fleet mod reads one
        // from the weapon's WeaponOptics1 bone, not ported).
        g->applier->SetForwardStop(std::numeric_limits<float>::infinity());
    }
    // RunBackend turns tracking on once the aim hooks are in, so a hook that fails to go in after
    // this one leaves the view clean rather than posed with the aim following the head.
    uht::view::SetTrackingEnabled(false);
    uht::view::SetWorldSpaceYaw(config.world_space_yaw);
    if (g->profile.worldSpaceYaw) uht::view::PinWorldSpaceYaw(*g->profile.worldSpaceYaw);

    cameraunlock::hooks::InitializeHooksOrThrow();
    if (cleanFrom) {
        Hook(cleanFrom, reinterpret_cast<void*>(&BoundsDetour), &g_bounds, "the auto-aim screen projection");
        log::Line("view: the auto-aim screen projection at RVA 0x%llx is hooked to put the clean camera back at its first call after a camera update",
                  static_cast<unsigned long long>(cleanFrom - map.base));
    }
    if (skyCamera) {
        Hook(skyCamera, reinterpret_cast<void*>(&SkyDetour), &g_sky, "the sky camera's update");
        log::Line("view: the sky camera's update at RVA 0x%llx takes the view", static_cast<unsigned long long>(skyCamera - map.base));
    }
    Hook(discovery.update, reinterpret_cast<void*>(&Detour), &g->original, "TESCamera::Update");
    log::Line("view: detoured TESCamera::Update at RVA 0x%llx (PlayerCamera slot %d)",
              static_cast<unsigned long long>(discovery.update - map.base), discovery.layout.updateSlot);
    log::Line("view: profile %s, %zu game gates, cursor gate %s, zoom compensation %s", g->profile.source.c_str(),
              g->profile.gates.size(), g->profile.cursorGate ? "on" : "off", g->profile.zoom.enabled ? "on" : "off");
}

}  // namespace uht::creation::view
