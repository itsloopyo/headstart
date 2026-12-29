// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "crosshair.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "crosshair_place.h"
#include "eyes.h"
#include "game.h"
#include "red_frame.h"
#include "rtti.h"
#include "view.h"

namespace uht::red::crosshair {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;
namespace place = crosshair_place;

// The game's crosshair controllers: the two bases and each weapon's own
// (cyberpunk-2077-headtracking modules/builtin_crosshair.lua:1359-1378, from
// the game's script table). The persistent dot is a separate always-on
// element and is left where it is.
constexpr const char* kControllers[] = {
    "gameuiCrosshairBaseGameController",
    "gameuiCrosshairContainerController",
    "CrosshairGameController",
    "CrosshairGameController_Basic",
    "CrosshairGameController_BlackwallForce",
    "CrosshairGameController_Hercules",
    "CrosshairGameController_Jailbreak_Power",
    "CrosshairGameController_Jailbreak_Smart",
    "CrosshairGameController_Jailbreak_Tech",
    "CrosshairGameController_Launcher",
    "CrosshairGameController_Mantis_Blade",
    "CrosshairGameController_Melee",
    "CrosshairGameController_NoWeapon",
    "CrosshairGameController_Rasetsu",
    "CrosshairGameController_Simple",
    "CrosshairGameController_Smart_Rifl",
    "CrosshairGameController_Tech_Hex",
    "CrosshairGameController_Tech_Round",
};
// The HUD of a car with a weapon out draws its bracket reticle in canvases of
// its own under this controller's root, which no crosshair controller owns.
// The game's script table names it without the gameui prefix; both are tried
// (the same file, 1384-1391).
constexpr const char* kDriverCombat[] = {"DriverCombatHUDGameController", "gameuiDriverCombatHUDGameController"};
// The bracket canvases: _v2 is the current design, the plain one the old, and
// _trail the trailing animation (the same file, 1317-1328).
constexpr const char* kBracketWidgets[] = {"crosshair_brackets", "crosshair_brackets_v2", "crosshair_brackets_trail"};
constexpr int kBracketDepth = 8;
// The on-kill and on-hit markers, each its own controller with its own root
// (the same file, 115-124).
constexpr const char* kKillMarker = "KillMarkerGameController";
constexpr const char* kHitIndicator = "TargetHitIndicatorGameController";
// The hit indicator puts its markers back at the centre as it spawns, animates
// and sways them, between two frames; after each of these they are put back on
// the aim at once (the same file, 1451-1469).
constexpr const char* kHitRewriteBy[] = {"OnDamageAdded", "OnKillAdded", "PlayAnimation",
                                         "OnSway", "UpdateWidgetPosition", "OnNormalizeAndSaveSwayEvent"};
// A smart weapon pools one target bracket per enemy inside the crosshair tree
// and projects each onto its target itself (the same file, 126-147).
constexpr const char* kSmartBucket = "bucket";
constexpr const char* kSmartBucketController = "Crosshair_Smart_Rifl_Bucket";
constexpr int kSmartDepth = 10;
constexpr std::uint64_t kSmartRescanMs = 500;

// Calls the engine makes into a live controller: when it is made, and as the
// aim, the spread and the crosshair's state change (the same file, 1477-1481).
constexpr const char* kSeenBy[] = {"OnInitialize", "OnBulletSpreadChanged", "UpdateCrosshairState", "OnCurrentRaycastTarget"};
constexpr const char* kGoneBy = "OnUninitialize";

// How far the aim is followed out when nothing is hit, metres.
constexpr float kReachM = 200.0f;
// How far off screen a crosshair goes when the aim point is behind the view,
// in screen sizes (OFFSCREEN_REACH).
constexpr float kOffScreenReach = 4.0f;

enum Flag : std::uint8_t { kSeen = 1, kGone = 2, kRewrite = 4 };
struct Watched {
    void* function;
    std::uint8_t flags;
    bool operator<(const Watched& o) const { return function < o.function; }
};
std::vector<Watched> g_watched;  // sorted; written once before g_watching
std::atomic<bool> g_watching{false};
bool g_resolved = false;

using ExecFn = bool (*)(void* function, void* stack, void* unused);
ExecFn g_exec = nullptr;

enum class Kind { Crosshair, DriverCombat, KillMarker, HitIndicator };

// The controllers, taken on whatever thread the engine calls into their
// scripts, under g_lock. The lock is never held across a call into the game.
struct Controller {
    rtti::Weak weak;
    Kind kind;
};
SRWLOCK g_lock = SRWLOCK_INIT;
std::vector<Controller> g_controllers;
std::atomic<std::uint32_t> g_calls{0}, g_seen{0}, g_offThread{0}, g_moved{0};

std::uint32_t g_stackContext = 0;

// The two bases every crosshair controller derives from; a function found on
// a controller may be one it inherits from further up, which other
// controllers share, so what calls it is taken only when it is one of these
// or one of the other classes below.
void* g_bases[2] = {};
std::vector<void*> g_driverCombatClasses;
void* g_killClass = nullptr;
void* g_hitClass = nullptr;
void* g_bucketControllerClass = nullptr;

// The parts beyond the weapon's own crosshair. One that fails is logged and
// left to the game for the run; the crosshair goes on.
std::atomic<bool> g_bracketsOn{false}, g_hitOn{false}, g_smartOn{false}, g_mountedOn{false};

bool KindOf(void* cls, Kind& kind) {
    if (rtti::IsA(cls, g_bases[0]) || rtti::IsA(cls, g_bases[1])) return kind = Kind::Crosshair, true;
    for (void* c : g_driverCombatClasses)
        if (rtti::IsA(cls, c)) return kind = Kind::DriverCombat, true;
    if (g_killClass && rtti::IsA(cls, g_killClass)) return kind = Kind::KillMarker, true;
    if (g_hitClass && rtti::IsA(cls, g_hitClass)) return kind = Kind::HitIndicator, true;
    return false;
}

void Seen(void* object, bool gone) {
    void* cls = rtti::ClassOfOrNull(object);
    if (!cls) throw std::runtime_error("a call's context is not an object");
    Kind kind;
    if (!KindOf(cls, kind)) return;
    AcquireSRWLockExclusive(&g_lock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&g_lock); }
    } unlock;
    // An entry at this address that is not this object is one that has gone
    // and whose memory the new one took: it is dropped.
    g_controllers.erase(std::remove_if(g_controllers.begin(), g_controllers.end(),
                                       [&](const Controller& c) { return c.weak.Of() == object && (gone || !c.weak.Is(object)); }),
                        g_controllers.end());
    if (gone) return;
    for (const Controller& c : g_controllers)
        if (c.weak.Is(object)) return;
    g_controllers.push_back({rtti::Weak::Of(object), kind});
}

void HitRewrite(void* object);

bool Exec(void* function, void* stack, void* unused) {
    void* rewriteOn = nullptr;
    if (g_watching.load(std::memory_order_acquire) && stack) {
        g_calls.fetch_add(1, std::memory_order_relaxed);
        const auto it = std::lower_bound(g_watched.begin(), g_watched.end(), Watched{function, 0});
        if (it != g_watched.end() && it->function == function) {
            void* object = *reinterpret_cast<void**>(static_cast<std::uint8_t*>(stack) + g_stackContext);
            const bool mainThread = game::OnMainThread();
            if (object && (it->flags & (kSeen | kGone))) {
                if (!mainThread) g_offThread.fetch_add(1, std::memory_order_relaxed);
                g_seen.fetch_add(1, std::memory_order_relaxed);
                try {
                    Seen(object, (it->flags & kGone) != 0);
                } catch (const std::exception& e) {
                    static std::atomic<bool> logged{false};
                    if (!logged.exchange(true)) log::Line("crosshair: a controller was not taken: %s", e.what());
                }
            }
            if (object && (it->flags & kRewrite) && mainThread && g_hitOn.load(std::memory_order_relaxed)) rewriteOn = object;
        }
    }
    const bool result = g_exec(function, stack, unused);
    if (rewriteOn) HitRewrite(rewriteOn);
    return result;
}

// False, with the name added to `missing`, when the class has no such function.
bool Watch(std::vector<Watched>& w, void* cls, const char* name, std::uint8_t flags) {
    void* f = rtti::Function(cls, name);
    if (f) w.push_back({f, flags});
    return f != nullptr;
}

// Set as resolved only once it worked, so a crosshair tried again after a failed
// Resolve resolves again and fails the same way.
void Resolve() {
    g_bases[0] = rtti::Class(kControllers[0]);
    g_bases[1] = rtti::Class(kControllers[1]);
    if (!g_bases[0] || !g_bases[1]) throw std::runtime_error("the reflection has no crosshair controller bases");
    std::vector<Watched> w;
    std::string missing;
    const auto note = [&](const std::string& name) { missing += (missing.empty() ? "" : ", ") + name; };
    for (const char* name : kControllers) {
        void* cls = rtti::Class(name);
        if (!cls) {
            note(name);
            continue;
        }
        for (const char* m : kSeenBy) Watch(w, cls, m, kSeen);
        Watch(w, cls, kGoneBy, kGone);
    }
    if (w.empty()) throw std::runtime_error("none of the crosshair controllers' functions are in the reflection");

    g_driverCombatClasses.clear();
    for (const char* name : kDriverCombat)
        if (void* cls = rtti::Class(name)) {
            g_driverCombatClasses.push_back(cls);
            if (!Watch(w, cls, "OnInitialize", kSeen)) note(std::string(name) + ".OnInitialize");
            Watch(w, cls, kGoneBy, kGone);
        }
    if (g_driverCombatClasses.empty()) note("DriverCombatHUDGameController");
    g_bracketsOn = !g_driverCombatClasses.empty();

    g_killClass = rtti::Class(kKillMarker);
    g_hitClass = rtti::Class(kHitIndicator);
    if (!g_killClass) note(kKillMarker);
    if (!g_hitClass) note(kHitIndicator);
    for (const auto& [cls, name] : {std::pair{g_killClass, kKillMarker}, std::pair{g_hitClass, kHitIndicator}})
        if (cls) {
            if (!Watch(w, cls, "OnInitialize", kSeen)) note(std::string(name) + ".OnInitialize");
            Watch(w, cls, kGoneBy, kGone);
        }
    // The indicator's own calls also take it, so one made before this was
    // watching, or dropped by Off, is found again on the next hit.
    if (g_hitClass)
        for (const char* m : kHitRewriteBy)
            if (!Watch(w, g_hitClass, m, kRewrite | kSeen)) note(std::string(kHitIndicator) + "." + m);
    g_hitOn = g_killClass || g_hitClass;

    g_bucketControllerClass = rtti::Class(kSmartBucketController);
    g_smartOn = true;
    bool mounted = false;
    for (const place::MountedCrosshair& m : place::kMounted) {
        if (rtti::Class(m.controller)) mounted = true;
        else note(m.controller);
    }
    g_mountedOn = mounted;

    // One entry a function, its flags together: a function the classes share
    // through a parent is one function.
    std::sort(w.begin(), w.end());
    std::vector<Watched> merged;
    for (const Watched& x : w) {
        if (!merged.empty() && merged.back().function == x.function) merged.back().flags |= x.flags;
        else merged.push_back(x);
    }
    if (!missing.empty()) log::Line("crosshair: this build has no %s", missing.c_str());
    log::Line("crosshair: watching %zu functions of the crosshair, car HUD and hit marker controllers", merged.size());
    g_watched = std::move(merged);
    g_resolved = true;
    g_watching.store(true, std::memory_order_release);
}

// The game's window: the biggest visible top-level window of this process.
HWND Window() {
    static HWND hwnd = nullptr;
    static std::uint64_t lookedAt = 0;
    const std::uint64_t now = GetTickCount64();
    if (hwnd && IsWindow(hwnd)) return hwnd;
    if (now - lookedAt < 2000) return nullptr;
    lookedAt = now;
    struct Best {
        HWND h = nullptr;
        LONG area = 0;
    } best;
    EnumWindows(
        [](HWND h, LPARAM l) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) return TRUE;
            RECT r;
            if (!GetClientRect(h, &r)) return TRUE;
            auto* b = reinterpret_cast<Best*>(l);
            const LONG a = (r.right - r.left) * (r.bottom - r.top);
            if (a > b->area) *b = {h, a};
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&best));
    hwnd = best.h;
    return hwnd;
}

// The UI scale, or 0 while the game has no UI system (between sessions).
float InverseUiScale() {
    void* ui = rtti::System("gameuiGameSystemUI");
    if (!ui) return 0;
    static void* fn = nullptr;
    if (!fn) fn = rtti::Function(rtti::ClassOf(ui), "GetInverseUIScale", 0);
    if (!fn) throw std::runtime_error("the UI system has no GetInverseUIScale");
    float s = 0;
    rtti::Call(ui, fn, &s, {});
    if (!(s > 0)) throw std::runtime_error("the UI scale reads " + std::to_string(s));
    return s;
}

// Strong references to the live controllers of `kind`, the gone ones of every
// kind dropped. Taken before any call into the game: a call may lead the
// engine back into a controller's script, which changes the list.
std::vector<rtti::Handle> Live(Kind kind) {
    std::vector<rtti::Handle> live;
    AcquireSRWLockExclusive(&g_lock);
    g_controllers.erase(std::remove_if(g_controllers.begin(), g_controllers.end(),
                                       [&](const Controller& c) {
                                           rtti::Handle h = c.weak.Lock();
                                           if (!h) return true;
                                           if (c.kind == kind) live.push_back(std::move(h));
                                           return false;
                                       }),
                        g_controllers.end());
    ReleaseSRWLockExclusive(&g_lock);
    return live;
}

// The ink widget functions, found once on the widget classes every widget
// derives from.
struct Fns {
    void* getRoot = nullptr;
    void* getMargin = nullptr;
    void* setMargin = nullptr;
    void* compound = nullptr;  // inkCompoundWidget
    void* getName = nullptr;
    void* numChildren = nullptr;
    void* byIndex = nullptr;
    void* parent = nullptr;
    void* getTranslation = nullptr;
    void* setTranslation = nullptr;
    void* controller = nullptr;
    void* anchor = nullptr;
    void* hAlign = nullptr;
    void* vAlign = nullptr;
};
Fns g_fns;

void* Need(void* cls, const char* name, int params, const char* what) {
    void* f = rtti::Function(cls, name, params);
    if (!f) throw std::runtime_error(std::string(what) + " has no " + name);
    return f;
}

// What the crosshair itself needs: a widget's margin.
void ResolveMargin() {
    if (g_fns.getMargin) return;
    void* widget = rtti::Class("inkWidget");
    if (!widget) throw std::runtime_error("the reflection has no inkWidget");
    void* get = Need(widget, "GetMargin", 0, "inkWidget");
    if (rtti::TypeSize(rtti::ReturnType(get)) != 16) throw std::runtime_error("a widget's margin is not four floats");
    g_fns.setMargin = Need(widget, "SetMargin", 1, "inkWidget");
    g_fns.getMargin = get;
}

// What the car's brackets, the hit markers and the smart brackets need: the
// widget tree's names and children. Throws into the part that needs it, which
// then stays off.
void ResolveTree() {
    if (g_fns.byIndex) return;
    void* widget = rtti::Class("inkWidget");
    void* compound = rtti::Class("inkCompoundWidget");
    if (!widget || !compound) throw std::runtime_error("the reflection has no inkWidget or inkCompoundWidget");
    Fns f = g_fns;
    f.compound = compound;
    f.getName = Need(widget, "GetName", 0, "inkWidget");
    if (rtti::TypeSize(rtti::ReturnType(f.getName)) != 8) throw std::runtime_error("a widget's name is not a CName");
    f.numChildren = Need(compound, "GetNumChildren", 0, "inkCompoundWidget");
    if (rtti::TypeSize(rtti::ReturnType(f.numChildren)) != 4) throw std::runtime_error("GetNumChildren is not an Int32");
    f.byIndex = Need(compound, "GetWidgetByIndex", 1, "inkCompoundWidget");
    if (rtti::TypeSize(rtti::ParamType(f.byIndex, 0)) != 4) throw std::runtime_error("GetWidgetByIndex does not take an Int32");
    g_fns = f;
}

// What the car's brackets and the smart brackets need on top of the tree.
void ResolveTranslation() {
    if (g_fns.getTranslation) return;
    void* get = Need(rtti::Class("inkWidget"), "GetTranslation", 0, "inkWidget");
    if (rtti::TypeSize(rtti::ReturnType(get)) != 8) throw std::runtime_error("a widget's translation is not two floats");
    g_fns.getTranslation = get;
}

// What the smart brackets and the mounted weapons' markers need: the way up.
void ResolveParent() {
    if (!g_fns.parent) g_fns.parent = Need(rtti::Class("inkWidget"), "GetParentWidget", 0, "inkWidget");
}

// What only the mounted weapons' markers need on top of that.
void ResolvePlacement() {
    ResolveTranslation();
    ResolveParent();
    if (g_fns.vAlign) return;
    void* widget = rtti::Class("inkWidget");
    const auto need = [&](const char* name) {
        void* f = Need(widget, name, 0, "inkWidget");
        const std::uint32_t size = rtti::TypeSize(rtti::ReturnType(f));
        if (size == 0 || size > sizeof(std::int64_t)) throw std::runtime_error(std::string("a widget's ") + name + " is not an enum");
        return f;
    };
    g_fns.anchor = need("GetAnchor");
    g_fns.hAlign = need("GetHAlign");
    g_fns.vAlign = need("GetVAlign");
}

// What only the smart brackets need on top of that.
void ResolveSmart() {
    if (g_fns.controller) return;
    ResolveTranslation();
    ResolveParent();
    void* widget = rtti::Class("inkWidget");
    Fns f = g_fns;
    f.setTranslation = Need(widget, "SetTranslation", 1, "inkWidget");
    if (rtti::TypeSize(rtti::ParamType(f.setTranslation, 0)) != 8) throw std::runtime_error("SetTranslation does not take two floats");
    f.controller = Need(widget, "GetController", 0, "inkWidget");
    g_fns = f;
}

rtti::Handle RootOf(void* ctrl) {
    if (!g_fns.getRoot) g_fns.getRoot = rtti::Function(rtti::ClassOf(ctrl), "GetRootWidget", 0);
    if (!g_fns.getRoot) throw std::runtime_error("a controller has no GetRootWidget");
    return rtti::CallForHandle(ctrl, g_fns.getRoot, {});
}

// inkMargin: left, top, right, bottom.
void Margin(void* w, float out[4]) {
    alignas(16) float m[4] = {};
    rtti::Call(w, g_fns.getMargin, m, {});
    std::memcpy(out, m, sizeof m);
}

void SetMargin(void* w, const float m[4]) {
    alignas(16) float copy[4] = {m[0], m[1], m[2], m[3]};
    rtti::Call(w, g_fns.setMargin, nullptr, {copy});
}

void SetMarginAt(void* w, float left, float top) {
    const float m[4] = {left, top, 0, 0};
    SetMargin(w, m);
}

void Translation(void* w, float out[2]) {
    alignas(8) float t[2] = {};
    rtti::Call(w, g_fns.getTranslation, t, {});
    out[0] = t[0], out[1] = t[1];
}

void SetTranslation(void* w, float x, float y) {
    alignas(8) float t[2] = {x, y};
    rtti::Call(w, g_fns.setTranslation, nullptr, {t});
}

std::uint64_t NameOf(void* w) {
    std::uint64_t n = 0;
    rtti::Call(w, g_fns.getName, &n, {});
    return n;
}

int ChildCount(void* w) {
    if (!rtti::IsA(rtti::ClassOf(w), g_fns.compound)) return 0;
    std::int32_t n = 0;
    rtti::Call(w, g_fns.numChildren, &n, {});
    return n;
}

rtti::Handle Child(void* w, int i) {
    std::int32_t index = i;
    return rtti::CallForHandle(w, g_fns.byIndex, {&index});
}

// Writes (left, top) over the widget's margin when its gate admits it, keeping
// what landed: a margin large enough that the widget's layout bounds it lands
// short of what was asked, and a gate comparing the next frame against the
// asked value would take it for the engine's and stop writing, which leaves a
// reticle that reaches the screen's edge stuck to the head
// (cyberpunk-2077-headtracking modules/builtin_crosshair.lua:1813-1826).
void Gated(void* w, place::MarginGate& gate, float left, float top, std::uint64_t now) {
    float cur[4];
    Margin(w, cur);
    if (!gate.Admits(cur, left, top, now)) return;
    const float m[4] = {left, top, cur[2], cur[3]};
    SetMargin(w, m);
    float landed[4];
    Margin(w, landed);
    gate.Wrote(landed[0], landed[1]);
}

// A widget this moved, back at rest, unless the engine has taken it over.
void PutBack(void* w, const place::MarginGate& gate) {
    if (!gate.EverWrote()) return;
    float cur[4];
    Margin(w, cur);
    if (!gate.HoldsOurs(cur)) return;
    const float m[4] = {0, 0, cur[2], cur[3]};
    SetMargin(w, m);
}

// The parts beyond the weapon's crosshair: a failure puts that part's
// widgets back at rest where it can, turns the part off for the run, logged,
// and leaves the crosshair going.
template <class F, class B>
void Part(std::atomic<bool>& on, const char* what, F&& f, B&& back) {
    if (!on.load(std::memory_order_relaxed)) return;
    try {
        ResolveTree();
        f();
    } catch (const std::exception& e) {
        on = false;
        log::Line("crosshair: %s failed, and is left to the game for this run: %s", what, e.what());
        try {
            back();
        } catch (const std::exception& b) {
            log::Line("crosshair: %s could not be put back at rest either: %s", what, b.what());
        }
    }
}

// --- The weapon's crosshair -------------------------------------------------

// Main thread only: per root widget (several controllers can share one), keyed
// by its count block, which is its own for as long as anything holds it.
struct Root {
    place::MarginGate gate;
    rtti::Weak widget;
};
std::unordered_map<const void*, Root> g_roots;
// The margin last written, for the direction off screen.
float g_last[2] = {};

// Each live controller's root, once each.
std::vector<rtti::Handle> Roots(const std::vector<rtti::Handle>& live) {
    std::vector<rtti::Handle> roots;
    for (const rtti::Handle& ctrl : live) {
        rtti::Handle root = RootOf(ctrl.get());
        if (!root) continue;
        bool dup = false;
        for (const rtti::Handle& r : roots) dup = dup || r.Block() == root.Block();
        if (!dup) roots.push_back(std::move(root));
    }
    return roots;
}

void Write(const std::vector<rtti::Handle>& roots, float left, float top, std::uint64_t now) {
    for (const rtti::Handle& root : roots) {
        Root& r = g_roots[root.Block()];
        if (!r.widget.Of()) r.widget = rtti::Weak::Of(root.get());
        Gated(root.get(), r.gate, left, top, now);
    }
}

void ResetRoots() {
    for (auto it = g_roots.begin(); it != g_roots.end(); it = g_roots.erase(it)) {
        const rtti::Handle root = it->second.widget.Lock();
        if (root) PutBack(root.get(), it->second.gate);
    }
    g_last[0] = g_last[1] = 0;
}

// Roots no longer under a live controller are forgotten.
void Prune(const std::vector<rtti::Handle>& roots) {
    for (auto it = g_roots.begin(); it != g_roots.end();) {
        bool kept = false;
        for (const rtti::Handle& r : roots) kept = kept || r.Block() == it->first;
        it = kept ? std::next(it) : g_roots.erase(it);
    }
}

// --- The car's bracket reticle ----------------------------------------------

struct Bracket {
    rtti::Weak widget;
    place::MarginGate gate;
};
std::vector<Bracket> g_brackets;
const void* g_bracketsOf = nullptr;  // the car HUD controller's count block
bool g_bracketsMoved = false;

rtti::Weak FindByName(void* w, std::uint64_t name, int depth) {
    if (NameOf(w) == name) return rtti::Weak::Of(w);
    if (depth <= 0) return {};
    const int n = ChildCount(w);
    for (int i = 0; i < n; ++i) {
        const rtti::Handle c = Child(w, i);
        if (!c) continue;
        rtti::Weak found = FindByName(c.get(), name, depth - 1);
        if (found.Of()) return found;
    }
    return {};
}

void BracketsBack() {
    for (Bracket& b : g_brackets) {
        const rtti::Handle w = b.widget.Lock();
        if (w) PutBack(w.get(), b.gate);
        b.gate = {};
    }
    g_bracketsMoved = false;
}

// In a vehicle the brackets take the crosshair's margin, scaled, unless the
// game has them on a locked target; out of the vehicle they go back to rest.
// Left alone on foot, where they outlive the drive (the same file, 2356-2358,
// 2433-2439).
void Brackets(bool move, float left, float top, std::uint64_t now) {
    const std::vector<rtti::Handle> huds = Live(Kind::DriverCombat);
    if (huds.empty()) {
        g_brackets.clear();
        g_bracketsOf = nullptr;
        g_bracketsMoved = false;
        return;
    }
    const rtti::Handle& hud = huds.back();
    if (hud.Block() != g_bracketsOf) {
        g_brackets.clear();
        g_bracketsMoved = false;
        g_bracketsOf = hud.Block();
        const rtti::Handle root = RootOf(hud.get());
        if (root)
            for (const char* name : kBracketWidgets) {
                rtti::Weak w = FindByName(root.get(), rtti::Name(name), kBracketDepth);
                if (w.Of()) g_brackets.push_back({std::move(w), {}});
            }
        log::Line("crosshair: the car HUD's bracket reticle: %zu of %zu canvases", g_brackets.size(), std::size(kBracketWidgets));
    }
    if (!move) {
        if (g_bracketsMoved) BracketsBack();
        return;
    }
    ResolveTranslation();
    for (Bracket& b : g_brackets) {
        const rtti::Handle w = b.widget.Lock();
        if (!w) continue;
        float t[2], m[2];
        Translation(w.get(), t);
        place::BracketMargin(t, left, top, m);
        Gated(w.get(), b.gate, m[0], m[1], now);
    }
    g_bracketsMoved = true;
}

// --- The hit and kill markers -----------------------------------------------

struct HitAim {
    bool valid = false;
    float px = 0, py = 0, inverseUiScale = 0;
};
HitAim g_hitAim;
bool g_hitMoved = false;

void PlaceHitMarker(void* ctrl, bool indicator, float px, float py, float inverseUiScale) {
    const rtti::Handle root = RootOf(ctrl);
    if (!root) return;
    if (!indicator) {
        SetMarginAt(root.get(), px, py);
        return;
    }
    SetMarginAt(root.get(), 0, 0);
    const int n = ChildCount(root.get());
    for (int i = 0; i < n; ++i) {
        const rtti::Handle c = Child(root.get(), i);
        if (!c) throw std::runtime_error("the hit indicator's child " + std::to_string(i) + " is gone");
        SetMarginAt(c.get(), px * inverseUiScale, py * inverseUiScale);
    }
}

void HitMarkers(const HitAim& aim) {
    g_hitAim = aim;
    if (!aim.valid) return;
    for (const Kind k : {Kind::KillMarker, Kind::HitIndicator})
        for (const rtti::Handle& c : Live(k)) PlaceHitMarker(c.get(), k == Kind::HitIndicator, aim.px, aim.py, aim.inverseUiScale);
    g_hitMoved = true;
}

void HitMarkersBack() {
    g_hitAim = {};
    if (!g_hitMoved) return;
    for (const Kind k : {Kind::KillMarker, Kind::HitIndicator})
        for (const rtti::Handle& c : Live(k)) PlaceHitMarker(c.get(), k == Kind::HitIndicator, 0, 0, 1);
    g_hitMoved = false;
}

// Called on the main thread from inside the engine's call into the script,
// after the script ran: nothing may be thrown back into the game.
void HitRewrite(void* object) {
    if (!g_hitAim.valid || !g_fns.byIndex) return;
    try {
        void* cls = rtti::ClassOfOrNull(object);
        if (cls && rtti::IsA(cls, g_hitClass)) PlaceHitMarker(object, true, g_hitAim.px, g_hitAim.py, g_hitAim.inverseUiScale);
    } catch (const std::exception& e) {
        g_hitOn = false;
        log::Line("crosshair: the hit and kill markers failed, and are left to the game for this run: %s", e.what());
    }
}

// --- A smart weapon's target brackets ---------------------------------------

struct Smart {
    std::vector<rtti::Weak> list;
    std::uint64_t scannedAt = 0;
    bool scanned = false;
    enum class Find { Unknown, ByName, ByController } find = Find::Unknown;
    place::Channel channel = place::Channel::Unknown;
    place::ChannelProbe probe;
    float cancel[2] = {};
};
Smart g_smart;

bool IsBucket(void* w, bool byController) {
    if (!byController) return NameOf(w) == rtti::Name(kSmartBucket);
    if (!g_bucketControllerClass) return false;
    const rtti::Handle c = rtti::CallForHandle(w, g_fns.controller, {});
    return c && rtti::IsA(rtti::ClassOf(c.get()), g_bucketControllerClass);
}

// Depth 0 is a root the crosshair moves, never a bracket; a bracket's own
// children ride with it.
void CollectBuckets(void* w, int depth, bool byController, std::vector<rtti::Weak>& out) {
    if (depth > kSmartDepth) return;
    if (depth > 0 && IsBucket(w, byController)) {
        out.push_back(rtti::Weak::Of(w));
        return;
    }
    const int n = ChildCount(w);
    for (int i = 0; i < n; ++i) {
        const rtti::Handle c = Child(w, i);
        if (c) CollectBuckets(c.get(), depth + 1, byController, out);
    }
}

void ScanBuckets(const std::vector<rtti::Handle>& roots) {
    std::vector<rtti::Weak> out;
    const bool byController = g_smart.find == Smart::Find::ByController;
    for (const rtti::Handle& r : roots) CollectBuckets(r.get(), 0, byController, out);
    // Nothing by name: tried once by the brackets' logic controller, and
    // whichever finds them is kept, so a renamed library item is still found.
    if (out.empty() && g_smart.find == Smart::Find::Unknown) {
        for (const rtti::Handle& r : roots) CollectBuckets(r.get(), 0, true, out);
        if (!out.empty()) g_smart.find = Smart::Find::ByController;
    } else if (!out.empty() && g_smart.find == Smart::Find::Unknown) {
        g_smart.find = Smart::Find::ByName;
    }
    g_smart.list = std::move(out);
}

// The roots above `w` that hold a margin this wrote, each with what landed
// (cyberpunk-2077-headtracking modules/builtin_crosshair.lua:2088-2111).
template <class F>
void MovedAbove(void* w, F&& each) {
    rtti::Handle node = rtti::CallForHandle(w, g_fns.parent, {});
    for (int i = 0; i < kSmartDepth && node; ++i) {
        const auto root = g_roots.find(node.Block());
        if (root != g_roots.end()) {
            float m[4];
            Margin(node.get(), m);
            if (root->second.gate.HoldsOurs(m)) each(node.get(), m);
        }
        node = rtti::CallForHandle(node.get(), g_fns.parent, {});
    }
}

void WriteBuckets(float x, float y) {
    for (const rtti::Weak& b : g_smart.list) {
        const rtti::Handle w = b.Lock();
        if (!w) continue;
        if (g_smart.channel == place::Channel::Translation) SetTranslation(w.get(), x, y);
        else SetMarginAt(w.get(), x, y);
    }
}

// Each bracket is projected onto its target by the engine and then carried
// off it by the root it sits under; this takes that root's move back off it
// (the same file, 2113-2199).
void SmartBrackets(const std::vector<rtti::Handle>& roots, std::uint64_t now) {
    if (!g_smart.scanned || now - g_smart.scannedAt >= kSmartRescanMs) {
        g_smart.scanned = true;
        g_smart.scannedAt = now;
        ScanBuckets(roots);
    }
    if (g_smart.list.empty()) return;
    if (g_smart.channel == place::Channel::Unknown) {
        for (std::size_t i = 0; i < g_smart.list.size() && g_smart.channel == place::Channel::Unknown; ++i) {
            const rtti::Handle w = g_smart.list[i].Lock();
            if (!w) continue;
            float m[4], t[2];
            Margin(w.get(), m);
            Translation(w.get(), t);
            g_smart.channel = g_smart.probe.See(i, m, t);
        }
        if (g_smart.channel == place::Channel::Unknown) return;
        g_smart.probe.Clear();
        log::Line("crosshair: a smart weapon's target brackets are kept on their targets through their %s",
                  g_smart.channel == place::Channel::Translation ? "translation" : "margin");
    }
    const rtti::Handle first = g_smart.list.front().Lock();
    float x = 0, y = 0;
    if (first) MovedAbove(first.get(), [&](void*, const float m[4]) { x -= m[0], y -= m[1]; });
    if (x == 0 && y == 0 && g_smart.cancel[0] == 0 && g_smart.cancel[1] == 0) return;
    g_smart.cancel[0] = x, g_smart.cancel[1] = y;
    WriteBuckets(x, y);
}

void SmartBack() {
    if (g_smart.cancel[0] != 0 || g_smart.cancel[1] != 0) WriteBuckets(0, 0);
    g_smart.cancel[0] = g_smart.cancel[1] = 0;
}

// --- A mounted weapon's lock markers -----------------------------------------

struct Marker {
    rtti::Weak widget;
    place::TargetHold target;
    place::MarkerMargin margin;
};
std::unordered_map<const void*, Marker> g_markers;  // by the widget's count block

// The widget an inkWidgetRef field of a controller holds, empty for none.
rtti::Handle FieldWidget(void* ctrl, const char* field) {
    void* cls = rtti::ClassOf(ctrl);
    rtti::Property p = rtti::FindProperty(cls, field);
    // Whether the reflection keeps the scripts' m_ is not known.
    if (!p.type) p = rtti::FindProperty(cls, std::string("m_") + field);
    if (!p.type) throw std::runtime_error(std::string("the controller has no ") + field);
    const rtti::Property widget = rtti::FindProperty(p.type, "widget");
    if (!widget.type || widget.inHolder || rtti::TypeSize(widget.type) != 16 || widget.offset + 16 > rtti::TypeSize(p.type))
        throw std::runtime_error(std::string(field) + " is not a reference to a widget");
    // The words are the game's own weak handle: read, and never released here.
    rtti::Weak held;
    std::memcpy(held.Storage(), static_cast<const std::uint8_t*>(rtti::At(ctrl, p)) + widget.offset, 16);
    rtti::Handle strong = held.Lock();
    std::memset(held.Storage(), 0, 16);
    return strong;
}

void MarkersBack() {
    for (auto& [block, m] : g_markers) {
        const rtti::Handle w = m.widget.Lock();
        if (!w) continue;
        float cur[4];
        Margin(w.get(), cur);
        if (!m.margin.HoldsOurs(cur)) continue;
        const float back[4] = {m.margin.Rest()[0], m.margin.Rest()[1], cur[2], cur[3]};
        SetMargin(w.get(), back);
    }
    g_markers.clear();
}

std::int64_t EnumOf(void* w, void* get) {
    alignas(8) std::int64_t v = 0;
    rtti::Call(w, get, &v, {});
    return v;
}

place::Placement PlacementOf(void* w) {
    const rtti::Handle parent = rtti::CallForHandle(w, g_fns.parent, {});
    return {parent ? rtti::ClassOf(parent.get()) : nullptr, EnumOf(w, g_fns.anchor), EnumOf(w, g_fns.hAlign), EnumOf(w, g_fns.vAlign)};
}

std::string Describe(const place::Placement& p) {
    return "anchor " + std::to_string(p.anchor) + ", alignment " + std::to_string(p.hAlign) + " and " + std::to_string(p.vAlign);
}

void KeepMarker(const rtti::Handle& w, const char* field, const float forward[3]) {
    const place::Placement placement = PlacementOf(w.get());
    std::vector<place::MovedRoot> above;
    MovedAbove(w.get(), [&](void* root, const float m[4]) { above.push_back({{m[0], m[1]}, PlacementOf(root)}); });
    float translation[2];
    Translation(w.get(), translation);
    const std::optional<place::Shove> known = place::MarkerShove(placement, above, translation);
    static bool kept = false, left = false;
    if (!known && !std::exchange(left, true)) {
        std::string roots;
        for (const place::MovedRoot& r : above) roots += "; a root above it has " + Describe(r.placement);
        log::Line("crosshair: %s of a car's mounted weapon is left where the game puts it, and moves with the crosshair: whether its margin moves it as "
                  "far as the crosshair's is not known (it has %s%s)",
                  field, Describe(placement).c_str(), roots.c_str());
    } else if (known && (known->left != 0 || known->top != 0) && !std::exchange(kept, true)) {
        log::Line("crosshair: a car's mounted weapon keeps its lock markers on their targets, under %zu roots of the crosshair's", above.size());
    }
    Marker& m = g_markers[w.Block()];
    if (!m.widget.Of()) m.widget = rtti::Weak::Of(w.get());
    const place::Shove shove = known ? m.target.See(translation, forward, *known) : place::Shove{};
    if (shove.left == 0 && shove.top == 0 && !m.margin.EverWrote()) return;
    float cur[4], out[2];
    Margin(w.get(), cur);
    m.margin.For(cur, shove, out);
    const float to[4] = {out[0], out[1], cur[2], cur[3]};
    SetMargin(w.get(), to);
    float landed[4];
    Margin(w.get(), landed);
    m.margin.Wrote(landed);
}

void MountedMarkers(const std::vector<rtti::Handle>& live, const std::vector<rtti::Handle>& roots, const float forward[3]) {
    for (auto it = g_markers.begin(); it != g_markers.end();) it = it->second.widget.Lock() ? std::next(it) : g_markers.erase(it);
    for (const place::MountedCrosshair& mounted : place::kMounted) {
        void* cls = rtti::Class(mounted.controller);
        if (!cls) continue;  // named by Resolve
        for (const rtti::Handle& ctrl : live) {
            if (!rtti::IsA(rtti::ClassOf(ctrl.get()), cls)) continue;
            for (const char* field : mounted.markers) {
                const rtti::Handle w = field ? FieldWidget(ctrl.get(), field) : rtti::Handle{};
                if (!w) continue;
                if (std::any_of(roots.begin(), roots.end(), [&](const rtti::Handle& r) { return r.Block() == w.Block(); }))
                    throw std::runtime_error(std::string(field) + " is the crosshair's own root");
                KeepMarker(w, field, forward);
            }
        }
    }
}

// --- Together ----------------------------------------------------------------

constexpr const char* kBracketsPart = "the car's bracket reticle";
constexpr const char* kSmartPart = "a smart weapon's target brackets";
constexpr const char* kHitPart = "the hit and kill markers";
constexpr const char* kMountedPart = "a mounted weapon's lock markers";
void Nothing() {}

// The parts first: a weapon crosshair root that cannot be put back throws,
// and the parts are still put back before it does.
void ResetAll() {
    Part(g_bracketsOn, kBracketsPart, BracketsBack, Nothing);
    Part(g_smartOn, kSmartPart, SmartBack, Nothing);
    Part(g_hitOn, kHitPart, HitMarkersBack, Nothing);
    Part(g_mountedOn, kMountedPart, MarkersBack, Nothing);
    ResetRoots();
}

// Whether a hit or kill marker controller is known, without a call into the game.
bool MarkersKnown() {
    AcquireSRWLockShared(&g_lock);
    const bool any = std::any_of(g_controllers.begin(), g_controllers.end(),
                                 [](const Controller& c) { return c.kind == Kind::KillMarker || c.kind == Kind::HitIndicator; });
    ReleaseSRWLockShared(&g_lock);
    return any;
}

// Where the shot goes: along the clean view from the clean eye, to what it meets. False between sessions.
bool AimPoint(const view::Last& v, float (&point)[3]) {
    float fwd[3];
    frame::Forward(v.clean, fwd);
    const float from[3] = {static_cast<float>(v.cleanEye[0]), static_cast<float>(v.cleanEye[1]), static_cast<float>(v.cleanEye[2])};
    const float to[3] = {from[0] + fwd[0] * kReachM, from[1] + fwd[1] * kReachM, from[2] + fwd[2] * kReachM};
    const game::Cast cast = game::Raycast(from, to, game::Against::Shot, point);
    if (cast == game::Cast::Miss) std::copy(to, to + 3, point);
    return cast != game::Cast::Unavailable;
}

// What sits under the crosshair's roots and marks something else in the world.
void Riders(const view::Last& v, const std::vector<rtti::Handle>& live, const std::vector<rtti::Handle>& roots, std::uint64_t now) {
    Part(
        g_smartOn, kSmartPart,
        [&] {
            ResolveSmart();
            SmartBrackets(roots, now);
        },
        SmartBack);
    Part(
        g_mountedOn, kMountedPart,
        [&] {
            ResolvePlacement();
            float forward[3];
            frame::Forward(v.drawn, forward);
            MountedMarkers(live, roots, forward);
        },
        MarkersBack);
}

double Away(const double (&eye)[3], const float (&point)[3]) { return std::hypot(point[0] - eye[0], point[1] - eye[1], point[2] - eye[2]); }

}  // namespace

std::string Install(std::uintptr_t base, const discover::Found& found) {
    g_stackContext = found.stackContext;
    auto& hm = hooks::HookManager::Instance();
    void* at = reinterpret_cast<void*>(base + found.executeScripted);
    if (const auto s = hm.CreateHook(at, reinterpret_cast<void*>(&Exec), reinterpret_cast<void**>(&g_exec)); s != hooks::HookStatus::Ok)
        return std::string("no detour on the engine's call into a script: ") + hooks::HookStatusToString(s);
    if (const auto s = hm.EnableHook(at); s != hooks::HookStatus::Ok)
        return std::string("the detour on the engine's call into a script did not enable: ") + hooks::HookStatusToString(s);
    return {};
}

void Tick() {
    if (!g_resolved) Resolve();
    ResolveMargin();
    view::Last v;
    const view::Snapshot snap = view::TickView(v);
    const std::vector<rtti::Handle> live = Live(Kind::Crosshair);
    const std::vector<rtti::Handle> roots = Roots(live);
    Prune(roots);
    if (snap == view::Snapshot::Clean) {
        ResetAll();
        float point[3];
        if (eyes::InDepth() && !roots.empty() && AimPoint(v, point)) eyes::CrosshairAt(0.5f, 0.5f, Away(v.cleanEye, point));
        return;
    }
    const double fov = game::Fov();
    HWND hwnd = Window();
    RECT rc{};
    if (fov <= 0 || !hwnd || !GetClientRect(hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0) return;
    const float scale = InverseUiScale();
    if (scale <= 0) return;  // no UI system yet
    const bool markers = g_hitOn.load(std::memory_order_relaxed) && MarkersKnown();
    if (roots.empty() && !markers) return;  // nothing on screen to place
    if (eyes::Inside()) {
        // Our own mark is where the shot lands, in the world. The game's stays off its HUD.
        constexpr float kAway = -20000;
        if (!roots.empty()) Write(roots, kAway, kAway, GetTickCount64());
        g_last[0] = g_last[1] = kAway;
        if (g_bracketsMoved) Part(g_bracketsOn, kBracketsPart, BracketsBack, Nothing);
        Part(g_hitOn, kHitPart, HitMarkersBack, Nothing);
        if (!roots.empty()) Riders(v, live, roots, GetTickCount64());
        return;
    }

    float point[3];
    if (!AimPoint(v, point)) return;  // between sessions

    float left, top;
    const bool onView = place::MarginFor(v.drawn, v.drawnEye, point, fov, rc.right, rc.bottom, scale, left, top);
    HitAim aim;
    if (onView) aim = {true, place::MarginToPixels(left, scale), place::MarginToPixels(top, scale), scale};
    // The markers follow the aim with or without a crosshair on screen; the
    // rest of this is placed against the crosshair's roots.
    if (roots.empty()) {
        Part(g_hitOn, kHitPart, [&] { HitMarkers(aim); }, HitMarkersBack);
        return;
    }
    if (!onView) {
        const float reach = static_cast<float>(std::max(rc.right, rc.bottom)) * kOffScreenReach * scale * 0.5f;
        if (!place::OffScreen(g_last, reach, left, top)) return;
    }
    const std::uint64_t now = GetTickCount64();
    Write(roots, left, top, now);
    g_last[0] = left, g_last[1] = top;
    if (onView && eyes::InDepth())
        eyes::CrosshairAt(0.5f + place::MarginToPixels(left, scale) / rc.right, 0.5f + place::MarginToPixels(top, scale) / rc.bottom, Away(v.drawnEye, point));
    g_moved.fetch_add(1, std::memory_order_relaxed);

    // In a car, its chase camera included, as the fleet mod takes it
    // (Game.GetMountedVehicle, cyberpunk-2077-headtracking init.lua:641).
    Part(g_bracketsOn, kBracketsPart, [&] { Brackets(game::Mounted(), left, top, now); }, BracketsBack);
    Riders(v, live, roots, now);
    Part(g_hitOn, kHitPart, [&] { HitMarkers(aim); }, HitMarkersBack);
}

void Off() {
    g_watching.store(false, std::memory_order_release);
    Part(g_bracketsOn, kBracketsPart, BracketsBack, Nothing);
    Part(g_smartOn, kSmartPart, SmartBack, Nothing);
    Part(g_hitOn, kHitPart, HitMarkersBack, Nothing);
    Part(g_mountedOn, kMountedPart, MarkersBack, Nothing);
    g_brackets.clear();
    g_bracketsOf = nullptr;
    g_smart = {};
    // The weapon crosshairs are found again by their calls after a Resume;
    // the car HUD and the markers are kept, since the car HUD is only seen as
    // it is made.
    std::vector<Controller> gone;
    AcquireSRWLockExclusive(&g_lock);
    for (auto it = g_controllers.begin(); it != g_controllers.end();) {
        if (it->kind == Kind::Crosshair) {
            gone.push_back(std::move(*it));
            it = g_controllers.erase(it);
        } else {
            ++it;
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    // Released after the lock: letting go of a weak reference calls into the game.
    gone.clear();
    ResetRoots();
}

void Resume() {
    if (g_resolved) g_watching.store(true, std::memory_order_release);
}

Counts Take() {
    Counts c;
    AcquireSRWLockShared(&g_lock);
    for (const Controller& x : g_controllers) c.controllers += x.kind == Kind::Crosshair ? 1 : 0;
    ReleaseSRWLockShared(&g_lock);
    c.moved = g_moved.exchange(0, std::memory_order_relaxed);
    c.calls = g_calls.exchange(0, std::memory_order_relaxed);
    c.seen = g_seen.exchange(0, std::memory_order_relaxed);
    c.offThread = g_offThread.exchange(0, std::memory_order_relaxed);
    return c;
}

}  // namespace uht::red::crosshair
