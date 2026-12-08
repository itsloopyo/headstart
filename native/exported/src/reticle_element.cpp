// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>
#include <optional>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "hooks.h"
#include "reticle_parts.h"
#include "reticle_slots.h"
#include "view_hook.h"

namespace uht::exported::reticle::detail {
namespace {

namespace log = ::cameraunlock::logging;
using namespace types;

// The shapes of the element calls, `this` first: a vec3 returned by value
// comes back through a hidden pointer after `this`.
struct Shapes {
    std::size_t get = 0, set = 0, parent = 0, toLocal = 0, setVisible = 0, isVisible = 0;
};
Shapes g_shapes;

// --- An element ----------------------------------------------------------------
// Ported from dying-light-headtracking src/hud_crosshair.cpp.

// How far a place may drift from the one last written before it counts as
// the game having moved the element itself.
constexpr float kPositionTolerance = 0.01f;
// The nudge that reads which way a larger place moves the element, in its
// parent's units.
constexpr float kProbeStep = 16.0f;

// A vec3, with room past it for an engine that keeps four floats.
struct Vec {
    float v[4] = {};
};

bool Get(const Symbol& fn, std::uintptr_t ui, Vec& out) {
    std::uint64_t a[hooks::kArgs] = {ui, reinterpret_cast<std::uint64_t>(out.v)};
    return hooks::CallOn(fn.address, g_shapes.get, a).has_value();
}

bool Set(std::uintptr_t ui, const Vec& to) {
    std::uint64_t a[hooks::kArgs] = {ui, reinterpret_cast<std::uint64_t>(to.v)};
    return hooks::CallOn(g.reticle->setPosition.address, g_shapes.set, a).has_value();
}

std::uintptr_t Parent(std::uintptr_t ui) {
    std::uint64_t a[hooks::kArgs] = {ui};
    const auto r = hooks::CallOn(g.reticle->parent.address, g_shapes.parent, a);
    return r ? static_cast<std::uintptr_t>(*r) : 0;
}

// The element is measured in the UI's screen units (screen_position and
// size) rather than by to_local and get_top_left.
bool ByScreen() { return g.reticle->screenPosition.address != 0; }

// The topmost element `ui` sits in, or 0 when the chain does not end.
std::uintptr_t Root(std::uintptr_t ui) {
    std::uintptr_t at = ui;
    for (int depth = 0; depth < 64; ++depth) {
        const std::uintptr_t up = Parent(at);
        if (!up) return at;
        at = up;
    }
    return 0;
}

struct TreeShapes {
    std::size_t count = 0, child = 0;
};
TreeShapes g_tree;

TreeShapes TreeShapesOf(const BoundReticle& r) {
    return {hooks::ShapeOf({kThis}, kI32, r.childCount.undecorated), hooks::ShapeOf({kThis, kI32}, kPtr, r.child.undecorated)};
}

// Adds the elements with nothing below them, below `element`, to out[n..];
// false when a call fails, an element is missing, there are more than
// `capacity`, or the tree runs deeper than Root walks up.
bool CollectLeaves(const BoundReticle& r, const TreeShapes& sh, std::uintptr_t element, int depth, std::uintptr_t* out, int capacity,
                   int& n) {
    if (depth >= 64) return false;
    std::uint64_t self[hooks::kArgs] = {element};
    const auto count = hooks::CallOn(r.childCount.address, sh.count, self);
    if (!count) return false;
    const auto children = static_cast<std::int32_t>(*count);
    if (children < 0) return false;
    if (children == 0 && depth > 0) {
        if (n == capacity) return false;
        out[n++] = element;
        return true;
    }
    for (std::int32_t i = 0; i < children; ++i) {
        std::uint64_t at[hooks::kArgs] = {element, static_cast<std::uint32_t>(i)};
        const auto child = hooks::CallOn(r.child.address, sh.child, at);
        if (!child || !*child) return false;
        if (!CollectLeaves(r, sh, static_cast<std::uintptr_t>(*child), depth + 1, out, capacity, n)) return false;
    }
    return true;
}

// A window pixel in `element`'s own space.
bool ToLocal(std::uintptr_t element, double x, double y, float& lx, float& ly) {
    std::uint64_t a[hooks::kArgs] = {element, BitsOf(static_cast<float>(x), 0), BitsOf(static_cast<float>(y), 0),
                                     reinterpret_cast<std::uint64_t>(&lx), reinterpret_cast<std::uint64_t>(&ly)};
    return hooks::CallOn(g.reticle->toLocal.address, g_shapes.toLocal, a).has_value();
}

// An element at the bottom of the crosshair's tree, moved in place of the
// crosshair element (profile.h Reticle child). m: how far a unit of place
// along x, then along y, moves it on the UI's screen.
struct Leaf {
    std::uintptr_t ui = 0;
    Vec base;
    float appliedX = 0, appliedY = 0;
    float m[4] = {};
    bool probed = false;
};

// The game runs one element's UI callbacks on more than one worker thread.
// The table lock covers finding an element's entry and nothing else. The
// engine calls run under the entry's own lock, taken with a try: they run
// inside the game's UI update, and a worker blocked here while the holder
// waits on the engine would hang the game. A callback that finds its entry
// busy skips the frame's write, which the other callback makes anyway.
struct Element {
    bool failed = false, probed = false;
    // Given up on and tried again (TryAgain); a try that gets through a call lets the pose go.
    bool retrying = false;
    TryAgain again;
    float signX = 0, signY = 0;
    float unitX = 0, unitY = 0;  // screen units per parent unit, by screen only
    bool haveBase = false;
    Vec base;
    float appliedX = 0, appliedY = 0;
    bool hiddenByUs = false;
    bool takenBack = false;  // given back from reticle_slots.h's parked states
    std::vector<Leaf> leaves;  // with child_count and child: what is moved
};

// Something of the element's is moved or hidden: what a freed entry parks.
// A failed element is parked too: what giving up could not put back stays
// known, and it is not taken up again as if fresh.
bool Moved(const Element& e) {
    if (e.appliedX != 0 || e.appliedY != 0 || e.hiddenByUs) return true;
    return std::any_of(e.leaves.begin(), e.leaves.end(), [](const Leaf& l) { return l.appliedX != 0 || l.appliedY != 0; });
}

constexpr int kMaxElements = 4;
// An element not called for this long is taken to have gone (reticle_slots.h).
constexpr ULONGLONG kRetiredElementMs = 1000;

using Slots = ElementSlots<Element, kMaxElements>;
using Entry = Slots::Entry;
SRWLOCK g_tableLock = SRWLOCK_INIT;
Slots g_slots;
bool g_loggedFull = false;

Entry* Lookup(std::uintptr_t ui) {
    Slots::Outcome outcome;
    bool full = false, dropped = false;
    AcquireSRWLockExclusive(&g_tableLock);
    Entry* found = g_slots.Find(ui, GetTickCount64(), kRetiredElementMs, Moved, [](Element& e) { e.takenBack = true; }, outcome, dropped);
    if (outcome == Slots::Outcome::Full && !g_loggedFull) {
        g_loggedFull = true;
        full = true;
    }
    ReleaseSRWLockExclusive(&g_tableLock);
    if (outcome == Slots::Outcome::Added)
        log::Line("reticle: %s element %p found", g.reticle->spec.element.c_str(), reinterpret_cast<void*>(ui));
    if (outcome == Slots::Outcome::AddedBack)
        log::Line("reticle: %s element %p called again; what was moved or hidden on it is taken up where it was left",
                  g.reticle->spec.element.c_str(), reinterpret_cast<void*>(ui));
    if (dropped)
        log::Line("reticle: more than %zu %s elements went with something moved or hidden; the oldest is forgotten",
                  Slots::kMaxParked, g.reticle->spec.element.c_str());
    if (full)
        log::Line("reticle: more than %d %s elements are live; element %p stays where the game puts it", kMaxElements,
                  g.reticle->spec.element.c_str(), reinterpret_cast<void*>(ui));
    return found;
}

// An engine call on the element failed: the element is left where the game
// puts it until it is tried again (TryAgain), and the log says which call.
void GiveUp(std::uintptr_t ui, Element& e, const char* what) {
    e.failed = true;
    e.retrying = false;
    e.again.GaveUp(GetTickCount64());
    log::Line("reticle: element %p: %s failed, and it is left where the game puts it until it is tried again in %llu s",
              reinterpret_cast<void*>(ui), what, static_cast<unsigned long long>(e.again.waitMs / 1000));
    NoteElementFailed(ui, std::string("a call on the crosshair element failed: ") + what);
}

// Settles, per axis, whether a larger place moves the element right and down
// in its parent or the other way, which depends on how it is anchored.
bool Probe(std::uintptr_t ui, Element& e, double width, double height) {
    const BoundReticle& r = *g.reticle;
    const Symbol& corner = ByScreen() ? r.screenPosition : r.getTopLeft;
    Vec r0, t0, t1;
    if (!Get(r.getPosition, ui, r0)) {
        GiveUp(ui, e, "reading its place");
        return false;
    }
    Vec nudged = r0;
    nudged.v[0] += kProbeStep;
    nudged.v[1] += kProbeStep;
    // From where it reads once its own place is set (MeasureNudge).
    const bool moved = Set(ui, r0) && Get(corner, ui, t0) && Set(ui, nudged) && Get(corner, ui, t1);
    if (!Set(ui, r0)) {
        GiveUp(ui, e, "putting it back after the nudge");
        return false;
    }
    if (!moved) {
        GiveUp(ui, e, "nudging its place");
        return false;
    }
    e.signX = NudgeSign(t0.v[0], t1.v[0]);
    e.signY = NudgeSign(t0.v[1], t1.v[1]);
    e.unitX = (t1.v[0] - t0.v[0]) / kProbeStep;
    e.unitY = (t1.v[1] - t0.v[1]) / kProbeStep;
    const std::uintptr_t parent = Parent(ui);
    if (ByScreen()) {
        const std::uintptr_t root = parent ? Root(ui) : 0;
        Vec size;
        if (root) Get(r.size, root, size);
        log::Line("reticle: element %p at (%.1f %.1f), (%.1f %.1f) on the UI's screen; a nudge of %.0f moved it by (%.1f %.1f) "
                  "there; its topmost element %p is %.1f x %.1f on the %.0f x %.0f window",
                  reinterpret_cast<void*>(ui), r0.v[0], r0.v[1], t0.v[0], t0.v[1], kProbeStep, t1.v[0] - t0.v[0],
                  t1.v[1] - t0.v[1], reinterpret_cast<void*>(root), size.v[0], size.v[1], width, height);
    } else {
        float cx = 0, cy = 0;
        if (parent) ToLocal(parent, width * 0.5, height * 0.5, cx, cy);
        log::Line("reticle: element %p at (%.1f %.1f), top left (%.1f %.1f); a nudge moved its top left by (%.1f %.1f); the %.0f "
                  "x %.0f screen's middle is (%.1f %.1f) in its parent %p",
                  reinterpret_cast<void*>(ui), r0.v[0], r0.v[1], t0.v[0], t0.v[1], t1.v[0] - t0.v[0], t1.v[1] - t0.v[1], width,
                  height, cx, cy, reinterpret_cast<void*>(parent));
    }
    if (e.signX == 0 || e.signY == 0) {
        GiveUp(ui, e, "moving it (it did not move when its place was nudged)");
        return false;
    }
    if (!parent) {
        GiveUp(ui, e, "finding its parent to measure the screen in");
        return false;
    }
    e.probed = true;
    return true;
}

void ShowOrHide(std::uintptr_t ui, Element& e, bool hide) {
    const BoundReticle& r = *g.reticle;
    std::uint64_t a[hooks::kArgs] = {ui};
    if (hide && !e.hiddenByUs) {
        const auto visible = hooks::CallOn(r.isVisible.address, g_shapes.isVisible, a);
        if (!visible || (*visible & 0xFF) == 0) return;
        a[1] = 0;
        if (hooks::CallOn(r.setVisible.address, g_shapes.setVisible, a)) e.hiddenByUs = true;
    } else if (!hide && e.hiddenByUs) {
        a[1] = 1;
        if (hooks::CallOn(r.setVisible.address, g_shapes.setVisible, a)) e.hiddenByUs = false;
    }
}

constexpr int kMaxLeaves = 64;
std::atomic<bool> g_loggedRoot = false;

// Puts every moved leaf (all still in the tree: ApplyLeaves drops the rest,
// or all of them when it cannot tell, before any call) back where the game put it and shows the crosshair again,
// then gives up.
void GiveUpLeaves(std::uintptr_t ui, Element& e, const char* what) {
    bool back = true;
    for (Leaf& l : e.leaves)
        if (l.appliedX != 0 || l.appliedY != 0) back = Set(l.ui, l.base) && back;
    ShowOrHide(ui, e, false);
    back = back && !e.hiddenByUs;
    if (back) return GiveUp(ui, e, what);
    e.failed = true;
    e.retrying = false;
    e.again.GaveUp(GetTickCount64());
    log::Line("reticle: element %p: %s failed, and putting the elements below it back failed too; they stay where they were moved, or hidden, "
              "until it is tried again",
              reinterpret_cast<void*>(ui), what);
    NoteElementFailed(ui, std::string("a call on the crosshair element failed: ") + what);
}

// How a leaf moves on the UI's screen as its place is nudged along each axis.
bool ProbeLeaf(Leaf& l) {
    const BoundReticle& r = *g.reticle;
    const std::optional<Nudge> n = MeasureNudge(
        l.base, kProbeStep, [&](const Vec& to) { return Set(l.ui, to); }, [&](Vec& out) { return Get(r.screenPosition, l.ui, out); });
    if (!n) return false;
    std::copy(std::begin(n->m), std::end(n->m), l.m);
    l.probed = true;
    log::Line("reticle: element %p below the crosshair at (%.1f %.1f) on the UI's screen once its place is set, (%.1f %.1f) from where "
              "it was; a nudge of %.0f along x moved it by (%.1f %.1f) there, along y by (%.1f %.1f)",
              reinterpret_cast<void*>(l.ui), n->at.x, n->at.y, n->jump.x, n->jump.y, kProbeStep, n->m[0] * kProbeStep,
              n->m[1] * kProbeStep, n->m[2] * kProbeStep, n->m[3] * kProbeStep);
    return true;
}

// With child_count and child: the crosshair element stays where the game puts
// it, and each element at the bottom of its tree is moved by where the clean
// aim lands, measured on the UI's screen.
void ApplyLeaves(std::uintptr_t ui, Element& e, const std::uint64_t* args) {
    const BoundReticle& r = *g.reticle;
    const Runtime rt = view::RuntimeFor(args, r.hookParams.size());
    double width = 0, height = 0;
    if (!Screen(rt, width, height)) return;
    const std::optional<view::Drawn> drawn = view::LastDrawn();
    const bool tracked = drawn && drawn->fov > 0;
    const std::optional<Offset> at = tracked ? CleanAim(*drawn, rt, width, height) : std::nullopt;
    ShowOrHide(ui, e, tracked && !at);
    // Nothing to put back: the game's elements are left alone while off.
    if (!at && std::all_of(e.leaves.begin(), e.leaves.end(), [](const Leaf& l) { return l.appliedX == 0 && l.appliedY == 0; }))
        return;
    std::uintptr_t found[kMaxLeaves];
    int n = 0;
    if (!CollectLeaves(r, g_tree, ui, 0, found, kMaxLeaves, n)) {
        // Which of the moved ones are still there, and not freed, is not known.
        e.leaves.clear();
        return GiveUpLeaves(ui, e, "finding the elements below it (any it had moved stay where they are)");
    }
    // Only leaves still in the tree are kept: one the game took away may be
    // freed, and is never called again.
    std::erase_if(e.leaves, [&](const Leaf& l) { return std::find(found, found + n, l.ui) == found + n; });
    if (n == 0) return GiveUpLeaves(ui, e, "finding an element below it");
    double sx = 0, sy = 0;
    if (at) {
        const std::uintptr_t root = Root(ui);
        Vec size;
        if (!root || !Get(r.size, root, size) || !(size.v[0] > 0) || !(size.v[1] > 0))
            return GiveUpLeaves(ui, e, "reading the size of the topmost element it sits in");
        if (!g_loggedRoot.exchange(true))
            log::Line("reticle: the topmost element the crosshair sits in is %.1f x %.1f on the UI's screen, taken to cover the %.0f x "
                      "%.0f window",
                      size.v[0], size.v[1], width, height);
        sx = at->x * size.v[0] / width;
        sy = at->y * size.v[1] / height;
    }
    for (int i = 0; i < n; ++i) {
        Leaf* l = nullptr;
        for (Leaf& k : e.leaves)
            if (k.ui == found[i]) l = &k;
        if (!l) {
            Leaf added;
            added.ui = found[i];
            if (!Get(r.getPosition, added.ui, added.base)) return GiveUpLeaves(ui, e, "reading the place of an element below it");
            e.leaves.push_back(added);
            l = &e.leaves.back();
        }
        Vec cur;
        if (!Get(r.getPosition, l->ui, cur)) return GiveUpLeaves(ui, e, "reading the place of an element below it");
        if (std::fabs(cur.v[0] - (l->base.v[0] + l->appliedX)) > kPositionTolerance ||
            std::fabs(cur.v[1] - (l->base.v[1] + l->appliedY)) > kPositionTolerance) {
            // Placed by the game: moved from its new place. The nudge's
            // measure stays, as it comes from how the element is turned and
            // sized, not from where it is.
            l->base = cur;
            l->appliedX = l->appliedY = 0;
        }
        float dx = 0, dy = 0;
        if (at) {
            if (!l->probed && !ProbeLeaf(*l)) return GiveUpLeaves(ui, e, "nudging an element below it");
            const std::optional<Offset> d = PlaceFor(l->m, sx, sy);
            if (!d) return GiveUpLeaves(ui, e, "moving an element below it (a nudge did not move it across the screen)");
            dx = static_cast<float>(d->x);
            dy = static_cast<float>(d->y);
        }
        if (dx == l->appliedX && dy == l->appliedY) continue;
        Vec to = l->base;
        to.v[0] += dx;
        to.v[1] += dy;
        if (!Set(l->ui, to)) return GiveUpLeaves(ui, e, "setting the place of an element below it");
        l->appliedX = dx;
        l->appliedY = dy;
    }
}

// A state given back may be another element's, at a freed one's address: a
// hide the element no longer shows is not ours to undo.
void CheckTakenBack(std::uintptr_t ui, Element& e) {
    e.takenBack = false;
    if (!e.hiddenByUs) return;
    std::uint64_t a[hooks::kArgs] = {ui};
    const auto visible = hooks::CallOn(g.reticle->isVisible.address, g_shapes.isVisible, a);
    if (visible && (*visible & 0xFF) != 0) e.hiddenByUs = false;
}

void ApplyLocked(std::uintptr_t ui, Element& e, const std::uint64_t* args) {
    if (e.takenBack) CheckTakenBack(ui, e);
    if (e.failed) {
        if (!e.again.Due(GetTickCount64())) return NoteFailedElementCalled(ui);
        e.failed = false;
        e.retrying = true;
        e.again.Trying(GetTickCount64());
    } else if (e.retrying) {
        e.retrying = false;
        NoteElementPlaced(ui);
    }
    const BoundReticle& r = *g.reticle;
    if (r.child.address) return ApplyLeaves(ui, e, args);
    Vec cur;
    if (!Get(r.getPosition, ui, cur)) return GiveUp(ui, e, "reading its place");
    if (!e.haveBase || std::fabs(cur.v[0] - (e.base.v[0] + e.appliedX)) > kPositionTolerance ||
        std::fabs(cur.v[1] - (e.base.v[1] + e.appliedY)) > kPositionTolerance) {
        e.base = cur;
        e.appliedX = e.appliedY = 0;
        e.haveBase = true;
    }
    const Runtime rt = view::RuntimeFor(args, r.hookParams.size());
    double width = 0, height = 0;
    if (!Screen(rt, width, height)) return;
    // Probed with the element where the game put it, so the middle is
    // measured from there.
    if (!e.probed && e.appliedX == 0 && e.appliedY == 0 && !Probe(ui, e, width, height)) return;
    if (!e.probed) return;

    // No tracked view: the element goes back where the game put it.
    const std::optional<view::Drawn> drawn = view::LastDrawn();
    const bool tracked = drawn && drawn->fov > 0;
    const std::optional<Offset> at = tracked ? CleanAim(*drawn, rt, width, height) : std::nullopt;
    ShowOrHide(ui, e, tracked && !at);
    float offX = 0, offY = 0;
    if (at) {
        const std::uintptr_t parent = Parent(ui);
        if (!parent) return GiveUp(ui, e, "finding its parent");
        if (ByScreen()) {
            const std::uintptr_t root = Root(ui);
            Vec size;
            if (!root || !Get(r.size, root, size) || !(size.v[0] > 0) || !(size.v[1] > 0))
                return GiveUp(ui, e, "reading the size of the topmost element it sits in");
            offX = static_cast<float>(ParentUnits(at->x, width, size.v[0], e.unitX));
            offY = static_cast<float>(ParentUnits(at->y, height, size.v[1], e.unitY));
        } else {
            const Offset px = WindowPixel(*at, width, height);
            float cx = 0, cy = 0, tx = 0, ty = 0;
            if (!ToLocal(parent, width * 0.5, height * 0.5, cx, cy) || !ToLocal(parent, px.x, px.y, tx, ty))
                return GiveUp(ui, e, "turning a window pixel into its parent's units");
            offX = (tx - cx) * e.signX;
            offY = (ty - cy) * e.signY;
        }
    }
    if (offX != e.appliedX || offY != e.appliedY) {
        Vec to = e.base;
        to.v[0] += offX;
        to.v[1] += offY;
        if (!Set(ui, to)) return GiveUp(ui, e, "setting its place");
        e.appliedX = offX;
        e.appliedY = offY;
    }
}

std::uint64_t ElementHook(int slot, std::uint64_t* args) {
    const std::uint64_t result = hooks::CallOriginal(slot, args);
    const auto ui = static_cast<std::uintptr_t>(args[0]);
    if (!ui) return result;
    Entry* en = Lookup(ui);
    if (!en || !TryAcquireSRWLockExclusive(&en->lock)) return result;
    ApplyLocked(ui, en->state, args);
    ReleaseSRWLockExclusive(&en->lock);
    return result;
}

}  // namespace

int InstallElement(const BoundReticle& reticle, int firstSlot) {
    hooks::Reserve(firstSlot, static_cast<int>(reticle.elementHooks.size()));
    g_shapes.get = hooks::ShapeOf({kThis, kPtr}, kPtr, reticle.getPosition.undecorated);
    g_shapes.set = hooks::ShapeOf({kThis, kPtr}, kVoid, reticle.setPosition.undecorated);
    g_shapes.parent = hooks::ShapeOf({kThis}, kPtr, reticle.parent.undecorated);
    if (!reticle.toLocal.undecorated.empty())
        g_shapes.toLocal = hooks::ShapeOf({kThis, kF32, kF32, kPtr, kPtr}, kVoid, reticle.toLocal.undecorated);
    if (reticle.child.address) g_tree = TreeShapesOf(reticle);
    g_shapes.setVisible = hooks::ShapeOf({kThis, kBool}, kVoid, reticle.setVisible.undecorated);
    g_shapes.isVisible = hooks::ShapeOf({kThis}, kBool, reticle.isVisible.undecorated);
    int slot = firstSlot;
    for (const BoundReticle::ElementHook& h : reticle.elementHooks) {
        hooks::Repoint(slot++, h.fn.address, h.slots, hooks::ShapeOf({kThis}, kVoid, h.fn.undecorated), &ElementHook,
                       h.fn.undecorated);
    }
    log::Line("reticle: the %s element is moved onto the aim after each of its %zu hooks", reticle.spec.element.c_str(),
              reticle.elementHooks.size());
    return slot;
}

}  // namespace uht::exported::reticle::detail

namespace uht::exported::reticle {

int Leaves(const BoundReticle& reticle, std::uintptr_t element, std::uintptr_t* out, int capacity) {
    int n = 0;
    return detail::CollectLeaves(reticle, detail::TreeShapesOf(reticle), element, 0, out, capacity, n) ? n : -1;
}

}  // namespace uht::exported::reticle
