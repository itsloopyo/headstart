// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_view_hook.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "id_frame.h"
#include "idtech_crosshair.h"
#include "idtech_gates.h"
#include "idtech_kept_views.h"
#include "idtech_model_fov.h"
#include "idtech_types.h"
#include "idtech_view_fit.h"
#include "idtech_world.h"
#include "pose_applier.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idtech::view_hook {
namespace {

namespace log = ::cameraunlock::logging;
using idt::Mat3;
using idt::Vec3;
using kept_views::Keep;
using kept_views::KeptClean;

// The renderer draws more than one view a frame (a mirror, a screen in the
// world); a call this soon after the frame's first, with the same clean view,
// gets the same pose.
constexpr double kSameFrameMs = 2.0;

const cameraunlock::memory::ProcessMemory g_mem;

struct State {
    const Discovery* d = nullptr;
    profile::Profile profile;
    double cmPerUnit = 2.54;
    std::unique_ptr<ViewFitter> fitter;
    std::unique_ptr<view::PoseApplier> applier;
    std::unique_ptr<world::LeanTrace> lean;
    bool lightFollows = false;
    bool hud = false;
    std::atomic<DWORD> frameThread{0};
    // Held around the applier's Replay and Compute outside handed views (which
    // hold g_handedCompute), and where views are kept, from reading the view
    // on.
    std::mutex compute;
    std::atomic<bool> fitted{false};
};

State g;
std::atomic<bool> g_armed{false};

// What one call wrote, put back when it returns: one slot per depth of
// render calls on the thread, so a call made from inside another restores its
// own writes and leaves the outer call's for the outer return. Calls nested
// deeper than the slots take no pose. For a handed view the slot only marks
// that the call took part; what goes back is in its InFlight record.
struct Written {
    std::uintptr_t view = 0;
    Vec3 eyes[kMaxOrigins];
    Mat3 axis;
    bool inhibit = false;
    std::uint8_t inhibitWas = 0;
    model_fov::Saved modelFovs{};  // handed views only
    // What was written, so a view the game refilled during the call is left
    // as the game made it (handed views only).
    Vec3 wroteEye;
    Mat3 wroteAxis;
};
constexpr int kMaxDepth = 4;
thread_local Written t_written[kMaxDepth];
// How many render calls deep the thread is: only the outermost is offered to
// the fitter, so a call made from inside another neither replaces nor skips
// the outer one's mark.
thread_local int t_depth = 0;

Written* WrittenSlot() { return t_depth >= 1 && t_depth <= kMaxDepth ? &t_written[t_depth - 1] : nullptr; }

bool Same(const void* a, const void* b, std::size_t n) { return std::memcmp(a, b, n) == 0; }

template <class T>
T& At(std::uintptr_t view, std::int32_t offset) {
    return *reinterpret_cast<T*>(view + static_cast<std::uintptr_t>(offset));
}

// id Tech 4's viewID, where the profile says it is one and discovery found it.
bool HasViewId() { return g.d->generation == Generation::Tech4 && g.profile.playerViewGate && g.d->viewIdAt >= 0; }
std::int32_t ViewId(std::uintptr_t view) { return HasViewId() ? At<std::int32_t>(view, g.d->viewIdAt) : 0; }

bool SameEye(const Vec3& a, const Vec3& b) { return std::fabs(a.x - b.x) < 1 && std::fabs(a.y - b.y) < 1 && std::fabs(a.z - b.z) < 1; }

// Says what the first views look like: the first view of each viewID where
// the view has one (id Tech 4), otherwise the first view from each of a few
// eyes that stand still from one call to the next, since a menu's own camera
// is told apart only by where it stands and which way it looks.
void NoteView(std::uintptr_t view, const Vec3& eye, const Mat3& axis, float fovY) {
    static std::mutex lock;
    static int logged = 0;
    static std::int32_t ids[16];
    static Vec3 eyes[8];
    static Vec3 last{};
    static int idCount = 0, eyeCount = 0;
    const bool hasIds = HasViewId();
    const std::int32_t viewId = ViewId(view);
    {
        std::lock_guard<std::mutex> hold(lock);
        bool first = logged < 4;
        if (first) ++logged;
        if (hasIds && idCount < 16) {
            bool known = false;
            for (int i = 0; i < idCount; ++i) known = known || ids[i] == viewId;
            if (!known) ids[idCount++] = viewId, first = true;
        }
        if (!hasIds && eyeCount < 8 && SameEye(eye, last)) {
            bool known = false;
            for (int i = 0; i < eyeCount; ++i) known = known || SameEye(eyes[i], eye);
            if (!known) eyes[eyeCount++] = eye, first = true;
        }
        last = eye;
        if (!first) return;
    }
    log::Line("view: thread %lu, view 0x%llx%s%s, eye (%.1f %.1f %.1f) forward (%.3f %.3f %.3f), fov_y %.2f",
              GetCurrentThreadId(), static_cast<unsigned long long>(view), hasIds ? ", viewID " : "",
              hasIds ? std::to_string(viewId).c_str() : "", eye.x, eye.y, eye.z, axis.m[0], axis.m[1], axis.m[2], fovY);
}

#ifdef UHT_DEV_INPUT
// Dev builds: the two words where a renderView_t that keeps its angles 0x18 in
// (BRINK's) would keep a viewID, each time they change, to tell the player's
// view from a menu's, an intro's or a death camera's.
void NoteViewWords(std::uintptr_t view, const Vec3& eye) {
    static int logged = 0;
    static std::int32_t last[2] = {INT32_MIN, INT32_MIN};
    const std::int32_t at = g.fitter->Layout().fovX - 0x18;
    if (at < 0 || logged >= 64) return;
    const std::int32_t w[2] = {At<std::int32_t>(view, at), At<std::int32_t>(view, at + 4)};
    if (w[0] == last[0] && w[1] == last[1]) return;
    last[0] = w[0], last[1] = w[1];
    ++logged;
    log::Line("view: words at +0x%x: %d %d, eye (%.1f %.1f %.1f)", at, w[0], w[1], eye.x, eye.y, eye.z);
}
#endif

// id Tech 6 hands the bad FOVs function (a projection helper) the renderer's
// own copy of the frame's view, idRenderView.r, with
// idRenderView.projectionMatrix to fill (DOOMx64vk.exe 0x1830b80,
// NewColossus_x64vk.exe 0x7ff7f0), and also the game's own views
// (idView.gameview, NewColossus_x64vk.exe 0x1008100), which the game keeps
// from frame to frame and hands the renderer to copy. A pose left in one of
// the game's views went into the renderer's copy as its clean view and was
// put on again: Wolfenstein II drew a 20 degree head turn as 40 and let the
// view run off into the void. So the pose goes only on the renderer's copy:
// the call whose second argument sits as far past the first as
// projectionMatrix sits past r. Unset in 32-bit games, which are not looked
// at, and where the type tables do not name these fields (Indiana Jones), and
// then every view handed over takes the pose.
std::optional<std::intptr_t> g_copyToMatrix;
// renderView_t's vieworg and viewaxis, which the fitted layout must agree with.
std::int32_t g_viewOrigin = 0, g_viewAxis = 0;
std::atomic<bool> g_layoutRefused{false};
std::atomic<bool> g_copySeen{false};
// renderView_t.inhibitModelFovScale, set on the copy while the pose moves it.
// The hands and gun are drawn through a projection of their own FOV (the
// model's fovScale, DOOMx64vk.exe 0x1ade630), so a turned view turned them
// further than the world: under a 20 degree head turn DOOM's pistol sight
// moved 427 pixels across a 1280 wide view where the world at its centre
// moved 233. The engine's own note on the field is that stereoscopic
// rendering must not let the hands use an inconsistent FOV, and a head pose
// is the same case.
std::optional<std::int32_t> g_inhibitModelFovScale;
// The first-person models' own FOVs in a handed view, set to the world's while
// the pose moves it, for the same reason.
model_fov::Layout g_modelFovs;

// DOOM: The Dark Ages hands the render function the idRenderView itself, and
// the function copies its g into its r as its first call and draws from r
// (idtech_discovery.h CopiesHandedView). The first argument is then the view,
// laid out as the type tables give renderView_t, and every call is the
// renderer's own: the pose goes into g before the call, reaches r through the
// copy, and g is put back once the call returns. The angles are fov_x and
// fov_y by name, since the nearest pair before the eye in that build is
// nominalFOVX and nominalFOVY, which a zoom leaves alone.
struct HandedView {
    std::int32_t r = 0;  // idRenderView.r
    ViewLayout layout;
};
std::optional<HandedView> g_handed;
// The Dark Ages draws its views from whichever job thread is free, a
// different one from frame to frame (DOOMTheDarkAges.exe 1.12.62.0: four
// threads drew the title view within 20 ms, w-doom-darkages 2026-11-09), so
// no one thread is the frame's. Each call reads g, computes the pose and
// writes it into g under this lock, so no call reads another's half-written
// view. A pose computed for the same clean view within kSameFrameMs is
// replayed rather than computed again.
std::mutex g_handedCompute;
// Handed views with a call under way, under g_handedCompute. A call handed a
// view another call is still drawing finds that call's pose already in g and
// draws from it as it is, where reading it as clean posed it twice; the last
// call to return puts g back.
struct InFlight {
    int calls = 0;
    Written saved;
};
std::vector<InFlight> g_inFlight;

InFlight* FindInFlight(std::uintptr_t view) {
    for (InFlight& f : g_inFlight)
        if (f.saved.view == view) return &f;
    return nullptr;
}
#ifdef UHT_DEV_INPUT
// Dev builds: handed render calls under way, at every depth; one that starts
// at depth 1 while another is under way was started by another thread.
std::atomic<int> g_handedCalls{0};
#endif

#ifdef UHT_DEV_INPUT
// Dev builds, handed views: renderView_t fields that may tell a cutscene, the
// death camera, the map or a menu from play, each time one changes on a view,
// with the view it changed on. Called under g_handedCompute.
struct ViewField {
    std::string name;
    std::int32_t offset = 0;
    std::int32_t size = 0;
    bool isFloat = false;
    std::map<std::uintptr_t, std::string> last;
    int logged = 0;
};
std::vector<ViewField> g_viewFields;

void NoteViewFields(std::uintptr_t view) {
    constexpr int kPerField = 80;
    for (ViewField& f : g_viewFields) {
        char buf[48];
        if (f.isFloat) std::snprintf(buf, sizeof buf, "%g", *reinterpret_cast<const float*>(view + f.offset));
        else if (f.size == 1) std::snprintf(buf, sizeof buf, "%u", *reinterpret_cast<const std::uint8_t*>(view + f.offset));
        else std::snprintf(buf, sizeof buf, "%d", *reinterpret_cast<const std::int32_t*>(view + f.offset));
        if (f.logged > kPerField) continue;
        std::string& last = f.last[view];
        if (last == buf) continue;
        last = buf;
        if (++f.logged > kPerField) log::Line("view: renderView_t.%s logged %d times, no longer logged", f.name.c_str(), kPerField);
        else log::Line("view: renderView_t.%s %s (view 0x%llx)", f.name.c_str(), buf, static_cast<unsigned long long>(view));
    }
}
#endif

#if defined(_WIN64)
void FindRendererCopy(const Discovery& d, const cameraunlock::memory::ModuleMap& map) {
    const idt::TypeInfo* types = Types(map);
    const idt::Field* r = types ? types->FindField("idRenderView", "r") : nullptr;
    const idt::Field* matrix = types ? types->FindField("idRenderView", "projectionMatrix") : nullptr;
    const idt::Field* origin = types ? types->FindField("renderView_t", "vieworg") : nullptr;
    const idt::Field* axis = types ? types->FindField("renderView_t", "viewaxis") : nullptr;
    if (!types) {
        log::Line("view: the game's type tables were not found (%s), so every view the render function is handed takes the pose",
                  TypesWhy().c_str());
        return;
    }
    if (!r || !matrix || !origin || !axis || r->type != "renderView_t" || !r->declarator.empty()) {
        log::Line("view: the type tables name no renderView_t idRenderView.r and .projectionMatrix with renderView_t's vieworg and viewaxis, so every view the render function is handed takes the pose");
        return;
    }
    g_copyToMatrix = static_cast<std::intptr_t>(matrix->offset) - r->offset;
    g_viewOrigin = origin->offset;
    g_viewAxis = axis->offset;
    const idt::Field* inhibit = types->FindField("renderView_t", "inhibitModelFovScale");
    if (inhibit && inhibit->size == 1) {
        g_inhibitModelFovScale = inhibit->offset;
        log::Line("view: renderView_t.inhibitModelFovScale (+0x%x) is set while the head pose moves the view, so a model's own FOV scale is not used", inhibit->offset);
    } else {
        log::Line("view: the type tables name no one-byte renderView_t.inhibitModelFovScale, so the hands and gun keep their own FOV and may turn further than the head");
    }
    const idt::Field* g0 = types->FindField("idRenderView", "g");
    if (g0 && g0->offset == 0 && g0->type == "renderView_t" && g0->declarator.empty() && CopiesHandedView(g_mem, map, d.render, r->offset)) {
        const idt::Field* fovX = types->FindField("renderView_t", "fov_x");
        const idt::Field* fovY = types->FindField("renderView_t", "fov_y");
        if (!fovX || !fovY || fovX->type != "float" || fovY->type != "float" || fovY->offset != fovX->offset + 4)
            throw std::runtime_error("the render function is handed the idRenderView and copies its g into r, and the type tables name no float renderView_t fov_x with fov_y after it");
        g_handed = HandedView{r->offset, ViewLayout{fovX->offset, {origin->offset}, axis->offset}};
        g_modelFovs = model_fov::Find(*types);
        if (g_modelFovs.count)
            log::Line("view: the FOVs the hands, the gun and the equipment launcher are drawn at (renderView_t %s) are set to the world's while the head pose moves the view",
                      g_modelFovs.Describe().c_str());
#ifdef UHT_DEV_INPUT
        for (const char* name : {"viewID", "cameraCut", "fov_x", "deathCamVision", "prowlerVision", "wallhackVision", "isDragon",
                                 "renderCinematicsFraming", "screenLetterboxTargetEnabled", "renderingAutomap", "slowMotionScale"}) {
            const idt::Field* f = types->FindField("renderView_t", name);
            if (!f || !f->declarator.empty() || (f->size != 1 && f->size != 4)) continue;
            g_viewFields.push_back({name, f->offset, f->size, f->type == "float"});
        }
#endif
        log::Line("view: the render function is handed the idRenderView and copies its g (+0) into r (+0x%x) first; the pose goes into g for the call and g is put back after, so it reaches only r",
                  r->offset);
        return;
    }
    log::Line("view: the pose goes only on the renderer's own copy of the view (idRenderView.r +0x%x, handed over with projectionMatrix +0x%x), never on the game's own views",
              r->offset, matrix->offset);
}
#endif

// The renderer's own copy, where the type tables name it; every view otherwise.
bool PosedCall(std::span<const std::uintptr_t> args) {
    if (g_handed) return !args.empty() && args[0];
    if (!g_copyToMatrix) return true;
    if (args.size() > 1 && args[0] && args[1] == args[0] + static_cast<std::uintptr_t>(*g_copyToMatrix)) {
        g_copySeen.store(true, std::memory_order_relaxed);
        return true;
    }
    return false;
}

void NoteUnposed(std::span<const std::uintptr_t> args) {
    static std::atomic<int> calls{0};
    if (g_copySeen.load(std::memory_order_relaxed) || calls.fetch_add(1, std::memory_order_relaxed) + 1 != 2400) return;
    log::Line("view: 2400 calls and not one was handed the renderer's copy of the view with its projectionMatrix (the last: 0x%llx, 0x%llx), so no view takes the pose",
              static_cast<unsigned long long>(args.empty() ? 0 : args[0]), static_cast<unsigned long long>(args.size() > 1 ? args[1] : 0));
}

// Which thread runs the frame: the first to draw. The view's layout is read
// off its calls, and with a lean trace only it computes the pose.
bool OnFrameThread() {
    DWORD owner = g.frameThread.load();
    if (!owner && g.frameThread.compare_exchange_strong(owner, GetCurrentThreadId())) {
        log::Line("view: thread %lu draws the frame; the view's layout is read off its calls", GetCurrentThreadId());
        return true;
    }
    return owner == GetCurrentThreadId();
}

// What each candidate argument holds, said when no layout has settled after
// many calls: a game whose view the fit does not read is diagnosed from this.
void ReportUnfitted(std::span<const std::uintptr_t> args) {
    static int calls = 0;
    static int next = 120;
    if (++calls != next) return;
    next = next == 120 ? 2400 : next * 2;
    log::Line("view: no layout has held over %d calls; what the arguments point at:", calls);
    for (std::size_t i = 0; i < args.size(); ++i) {
        float f[64] = {};
        if (!args[i] || !g_mem.Read(args[i], f, sizeof f)) {
            log::Line("view:   %s 0x%llx does not read", g.fitter->Name(i).c_str(), static_cast<unsigned long long>(args[i]));
            continue;
        }
        std::string line;
        char buf[24];
        for (int k = 0; k < 64; ++k) {
            std::snprintf(buf, sizeof buf, "%s%g", k % 8 ? " " : (k ? " | " : ""), f[k]);
            line += buf;
        }
        log::Line("view:   %s 0x%llx: %s", g.fitter->Name(i).c_str(), static_cast<unsigned long long>(args[i]), line.c_str());
    }
    for (const std::string& c : g.fitter->Describe()) log::Line("view:   layout %s", c.c_str());
}

// The fitter's mark on a view and its putting back, in one step so a game
// thread writing the word meanwhile is not undone, where the page is one the
// game can write.
bool SwapWord(std::uintptr_t at, std::uint32_t expected, std::uint32_t desired) {
    if (at % 4) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(at), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
    constexpr DWORD kWritable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (!(mbi.Protect & kWritable) || (mbi.Protect & PAGE_GUARD)) return false;
    return static_cast<std::uint32_t>(InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(at), static_cast<LONG>(desired),
                                                                 static_cast<LONG>(expected))) == expected;
}

// Whether this thread offered the fitter the call it is in.
thread_local bool t_offered = false;

bool Fitted(std::span<const std::uintptr_t> args, bool frameThread) {
    if (g.fitted.load(std::memory_order_acquire)) return true;
    if (!frameThread || t_depth != 1) return false;
    t_offered = true;
    if (!g.fitter->Offer(g_mem, args)) {
        ReportUnfitted(args);
        return false;
    }
    log::Line("view: the %s argument is the view: %s", g.fitter->ChosenName().c_str(), g.fitter->Layout().Describe().c_str());
    for (const std::string& c : g.fitter->Describe()) log::Line("view:   from the layouts %s", c.c_str());
    const ViewLayout& l = g.fitter->Layout();
    if (g_copyToMatrix && (g.fitter->Chosen() != 0 || l.axis != g_viewAxis ||
                           std::find(l.origins.begin(), l.origins.end(), g_viewOrigin) == l.origins.end())) {
        log::Line("view: the fit disagrees with the type tables (renderView_t vieworg +0x%x, viewaxis +0x%x in the first argument), so the pose is not applied",
                  g_viewOrigin, g_viewAxis);
        g_layoutRefused.store(true, std::memory_order_release);
    }
#if defined(_WIN64)
    world::hud::NoteViewLayout(l.origins, l.axis);
#endif
    g.fitted.store(true, std::memory_order_release);
    return true;
}

// The player's view as given and as drawn, for the view lights that follow the head.
void NoteTurn(std::uintptr_t world, std::uintptr_t view, const Vec3& cleanEye, const Mat3& cleanAxis, const Vec3& drawnEye,
              const Mat3& drawnAxis, float aimDepth = 0) {
    if (!g.lightFollows && !g.hud) return;
    const ViewLayout& l = g.fitter->Layout();
    world::NoteView({ViewId(view), cleanEye, drawnEye, cleanAxis, drawnAxis, At<float>(view, l.fovX),
                     At<float>(view, l.fovX + 4), world, aimDepth});
}

// True while `view` still holds the tracked view `w` wrote into it.
bool Holds(std::uintptr_t view, const Written& w) {
    const ViewLayout& l = g.fitter->Layout();
    return Same(&At<Vec3>(view, l.origins.back()), &w.wroteEye, sizeof(Vec3)) && Same(&At<Mat3>(view, l.axis), &w.wroteAxis, sizeof(Mat3));
}

// Writes the tracked view into `view`, saving what it held. Every copy of
// the eye is saved before any is written, since copies can overlap.
void Write(std::uintptr_t view, const ViewLayout& l, Written& saved, const Vec3& eye, const Mat3& axis) {
    saved.view = view;
    saved.axis = At<Mat3>(view, l.axis);
    for (std::size_t i = 0; i < l.origins.size(); ++i) saved.eyes[i] = At<Vec3>(view, l.origins[i]);
    for (std::int32_t o : l.origins) At<Vec3>(view, o) = eye;
    At<Mat3>(view, l.axis) = axis;
    saved.wroteEye = eye;
    saved.wroteAxis = axis;
}

void Pre(std::span<const std::uintptr_t> args) {
    if (++t_depth == 1) t_offered = false;
#ifdef UHT_DEV_INPUT
    if (g_handed && g_handedCalls.fetch_add(1) > 0 && t_depth == 1) {
        static std::atomic<int> overlaps{0};
        if (overlaps.fetch_add(1) < 20)
            log::Line("view: a render call began on thread %lu (view 0x%llx) while another was under way", GetCurrentThreadId(),
                      static_cast<unsigned long long>(args.empty() ? 0 : args[0]));
    }
#endif
    Written* const w = WrittenSlot();
    if (!w) return;
    w->view = 0;
    w->inhibit = false;
    if (!PosedCall(args)) {
        NoteUnposed(args);
        return;
    }
    const bool frameThread = OnFrameThread();
    if (!Fitted(args, frameThread) || g_layoutRefused.load(std::memory_order_acquire)) return;
    const ViewLayout& l = g.fitter->Layout();
    const std::uintptr_t view = args[static_cast<std::size_t>(g.fitter->Chosen())];
    if (!view) return;
    std::unique_lock<std::mutex> computing;
    if (g_handed) {
        computing = std::unique_lock<std::mutex>(g_handedCompute);
        // A g the game refilled since the pose went in is clean again, and is
        // posed afresh below.
        if (InFlight* f = FindInFlight(view); f && Holds(view, f->saved)) {
            ++f->calls;
            w->view = view;
            return;
        }
    }

    const bool keep = g.d->generation != Generation::Tech4 && !g_handed;
    // Held from reading the view to keeping what was written, so a thread
    // drawing the same view never reads a pose half kept as clean.
    if (keep) computing = std::unique_lock<std::mutex>(g.compute);
    Mat3& axis = At<Mat3>(view, l.axis);
    Vec3 eye = At<Vec3>(view, l.origins.back());
    Mat3 cleanAxis = axis;
    if (keep) KeptClean(view, eye, axis, eye, cleanAxis);
    const float fovY = At<float>(view, l.fovX + 4);
    NoteView(view, eye, cleanAxis, fovY);
#ifdef UHT_DEV_INPUT
    if (frameThread) NoteViewWords(view, eye);
    if (g_handed) NoteViewFields(view);
#endif
    if ((HasViewId() && ViewId(view) <= 0) ||
        !idt::Finite(eye) || !idt::Orthonormal(cleanAxis)) {
        if (g.lightFollows || g.hud) world::NoteNoView();
        return;
    }

    uht::Vec3 location = idt::ToShared(eye, g.cmPerUnit);
    uht::Rot rotation = idt::AxisToRot(cleanAxis);
    const uht::Vec3 cleanLocation = location;
    const uht::Rot cleanRotation = rotation;
    // The Great Circle draws the player's view from a different job thread
    // from call to call (the owner's log of 2026-11-14: four threads drew the
    // one view object within 16 ms), and with the pose computed on the frame
    // thread alone the owner saw the head move at about 2 fps. So any thread
    // computes, one at a time, and a call repeating the frame's first replays
    // it. A lean trace walks the render world, so with one only the frame
    // thread computes, as before.
    if (!frameThread && g.lean) {
        g.applier->ApplyLast(location, rotation);
    } else {
        if (!computing.owns_lock()) computing = std::unique_lock<std::mutex>(g.compute);
        if (!g.applier->Replay(0, g.applier->MsSinceComputed() < kSameFrameMs, location, rotation)) {
            // In id Tech 4 `this` (the first argument) is the render world.
            const view::LeanQuery lean = g.lean ? g.lean->Query(args[0]) : view::LeanQuery{};
            const auto heldBy = [&eye, &cleanAxis] { return gates::HeldBy(eye, cleanAxis); };
            g.applier->Compute(0, location, rotation, fovY, heldBy, lean,
                               gates::ReadsAiming() ? std::function<bool()>(gates::Aiming) : std::function<bool()>{});
        }
    }
    const bool moved = location.x != cleanLocation.x || location.y != cleanLocation.y || location.z != cleanLocation.z ||
                       rotation.pitch != cleanRotation.pitch || rotation.yaw != cleanRotation.yaw || rotation.roll != cleanRotation.roll;
    if (!keep && !moved) {
        NoteTurn(args[0], view, eye, cleanAxis, eye, cleanAxis);
        return;
    }

    const Vec3 newEye = idt::FromShared(location, g.cmPerUnit);
    const Mat3 newAxis = idt::RotToAxis(rotation);
    if (!idt::Finite(newEye) || !idt::Orthonormal(newAxis)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) log::Line("view: the tracked view came out malformed and was not written");
        if (g.lightFollows || g.hud) world::NoteNoView();
        return;
    }
    if (keep) {
        for (std::int32_t o : l.origins) At<Vec3>(view, o) = newEye;
        axis = newAxis;
        if (g_inhibitModelFovScale && moved) At<std::uint8_t>(view, *g_inhibitModelFovScale) = 1;
        const float aimDepth = gates::AimDepth(eye, cleanAxis);
        Keep(view, newEye, newAxis, eye, cleanAxis, aimDepth);
        if (g.hud) NoteTurn(args[0], view, eye, cleanAxis, newEye, newAxis, aimDepth);
        return;
    }
    if (g_handed) {
        // The model matrix builder reads r, which the call fills from g.
        const float aimDepth = gates::AimDepth(eye, cleanAxis);
        Keep(view + static_cast<std::uintptr_t>(g_handed->r), newEye, newAxis, eye, cleanAxis, aimDepth);
        NoteTurn(args[0], view, eye, cleanAxis, newEye, newAxis, aimDepth);
        Written saved;
        if (g_inhibitModelFovScale) {
            std::uint8_t& inhibit = At<std::uint8_t>(view, *g_inhibitModelFovScale);
            saved.inhibit = true;
            saved.inhibitWas = inhibit;
            inhibit = 1;
        }
        saved.modelFovs = model_fov::DrawAtWorlds(view, g_modelFovs);
        Write(view, l, saved, newEye, newAxis);
        // A call still drawing from the earlier pose leaves it to the last one
        // out to put back the newest clean view.
        if (InFlight* f = FindInFlight(view)) {
            ++f->calls;
            f->saved = saved;
        } else {
            g_inFlight.push_back({1, saved});
        }
        w->view = view;
        return;
    }
    NoteTurn(args[0], view, eye, cleanAxis, newEye, newAxis);
    Write(view, l, *w, newEye, newAxis);
}

void Restore(std::uintptr_t view, const Written& w) {
    const ViewLayout& l = g.fitter->Layout();
    for (std::size_t i = 0; i < l.origins.size(); ++i) At<Vec3>(view, l.origins[i]) = w.eyes[i];
    At<Mat3>(view, l.axis) = w.axis;
    if (w.inhibit) At<std::uint8_t>(view, *g_inhibitModelFovScale) = w.inhibitWas;
    model_fov::PutBack(view, g_modelFovs, w.modelFovs);
}

// The game's own view goes back, so a frame drawn again from the same view
// (a repeated present, a stall) does not start from the tracked one.
void Post(std::uintptr_t view) {
    Written* const w = WrittenSlot();
    if (!view || !w || w->view != view) return;
    w->view = 0;
    if (!g_handed) {
        Restore(view, *w);
        return;
    }
    const std::lock_guard<std::mutex> handed(g_handedCompute);
    InFlight* const f = FindInFlight(view);
    if (--f->calls > 0) return;
    const Written saved = f->saved;
    g_inFlight.erase(g_inFlight.begin() + (f - g_inFlight.data()));
    // A handed idRenderView's g is the game's to refill for the next frame;
    // one it refilled during the call is not put back over.
    if (Holds(view, saved)) Restore(view, saved);
}

// What the call changed in the views offered to the fitter as it started.
void Returned(std::span<const std::uintptr_t> args) {
#ifdef UHT_DEV_INPUT
    if (g_handed) g_handedCalls.fetch_sub(1);
#endif
    if (--t_depth != 0 || !t_offered) return;
    t_offered = false;
    g.fitter->Returned(g_mem, args);
}

std::uintptr_t ChosenOf(std::span<const std::uintptr_t> args) {
    if (!g.fitted.load(std::memory_order_acquire)) return 0;
    return args[static_cast<std::size_t>(g.fitter->Chosen())];
}

void* g_original = nullptr;

#if defined(_WIN64)

using RenderFn = void*(__fastcall*)(void*, void*, void*, void*, void*, void*, void*, void*);

// Eight arguments are forwarded whatever the function takes: passing more
// than a callee reads is harmless, dropping one it reads is not. No object
// with a destructor here: __finally cannot share a function with unwinding.
void* __fastcall Detour(void* a1, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8) {
    const auto original = reinterpret_cast<RenderFn>(g_original);
    if (!g_armed.load(std::memory_order_acquire)) return original(a1, a2, a3, a4, a5, a6, a7, a8);
    const std::uintptr_t args[] = {reinterpret_cast<std::uintptr_t>(a1), reinterpret_cast<std::uintptr_t>(a2),
                                   reinterpret_cast<std::uintptr_t>(a3), reinterpret_cast<std::uintptr_t>(a4)};
    Pre(args);
    const std::uintptr_t view = ChosenOf(args);
    void* result = nullptr;
    __try {
        result = original(a1, a2, a3, a4, a5, a6, a7, a8);
    } __finally {
        Post(view);
        Returned(args);
    }
    return result;
}

std::vector<std::string> ArgumentNames(const Discovery&) { return {"rcx", "rdx", "r8", "r9"}; }

void* DetourFor(const Discovery&) { return reinterpret_cast<void*>(&Detour); }

#else

// The function is __thiscall: `this` in ecx, the arguments on the stack,
// popped by the callee. The detour is __fastcall, which takes ecx and edx in
// registers and the rest from the stack and pops them too; the stack
// arguments travel as one struct so the detour pops exactly what the function
// would.
template <int N>
struct Stack {
    std::uint32_t a[N];
};

template <int N>
std::uint32_t __fastcall Detour(void* ecx, void* edx, Stack<N> s) {
    using RenderFn = std::uint32_t(__fastcall*)(void*, void*, Stack<N>);
    const auto original = reinterpret_cast<RenderFn>(g_original);
    if (!g_armed.load(std::memory_order_acquire)) return original(ecx, edx, s);
    std::uintptr_t args[N + 1] = {reinterpret_cast<std::uintptr_t>(ecx)};
    for (int i = 0; i < N; ++i) args[i + 1] = s.a[i];
    Pre(args);
    const std::uintptr_t view = ChosenOf(args);
    std::uint32_t result = 0;
    __try {
        result = original(ecx, edx, s);
    } __finally {
        Post(view);
        Returned(args);
    }
    return result;
}

std::vector<std::string> ArgumentNames(const Discovery& d) {
    std::vector<std::string> out{"ecx"};
    for (std::uint32_t i = 0; i < d.stackBytes / 4; ++i) out.push_back("stack " + std::to_string(i + 1));
    return out;
}

void* DetourFor(const Discovery& d) {
    switch (d.stackBytes) {
        case 4: return reinterpret_cast<void*>(&Detour<1>);
        case 8: return reinterpret_cast<void*>(&Detour<2>);
        case 12: return reinterpret_cast<void*>(&Detour<3>);
        case 16: return reinterpret_cast<void*>(&Detour<4>);
        case 20: return reinterpret_cast<void*>(&Detour<5>);
        case 24: return reinterpret_cast<void*>(&Detour<6>);
        default:
            throw std::runtime_error("the render function pops " + std::to_string(d.stackBytes) +
                                     " bytes of arguments; the backend has detours for 4 to 24");
    }
}

#endif

// Says which views the pose is kept to.
void DescribeGates(const Discovery& d, const profile::Profile& p) {
    if (d.generation == Generation::Tech4 && !p.playerViewGate)
        log::Line("gates: every view, the profile turns the player view gate off");
    else if (d.generation == Generation::Tech4 && d.viewIdAt < 0)
        log::Line("gates: every view, menus and cameras that are not the player's too: the view's viewID was not found (%s)", d.viewIdWhy.c_str());
    else if (d.generation == Generation::Tech4)
        log::Line("gates: the player's own view only (viewID above 0, renderView_t +0x%x)", static_cast<unsigned>(d.viewIdAt));
    for (const profile::MenuEye& m : p.menuEyes)
        log::Line("gates: the pose is held off on views from (%.1f %.1f %.1f) looking (%.3f %.3f %.3f), a menu's camera", m.eye[0],
                  m.eye[1], m.eye[2], m.forward[0], m.forward[1], m.forward[2]);
    if (p.menuEyes.empty() && p.gates.empty() && d.generation != Generation::Tech4) log::Line("gates: none; every view the renderer draws takes the pose");
}

// Keeps a lean out of walls where the render world's Trace was found.
void InstallLeanCollision(const Discovery& d, const profile::Profile& p) {
    if (d.generation != Generation::Tech4) {
        log::Line("lean: not kept out of walls in id Tech 5 and later yet");
        feature::Off("lean-collision", "the id Tech backend has no trace for id Tech 5 and later, so a lean can go through walls");
    } else if (!p.collision.enabled) {
        log::Line("lean: the profile turns collision off");
        feature::Off("lean-collision", "the profile turns it off, so a lean can go through walls");
    } else if (!d.trace) {
        log::Line("lean: not kept out of walls: %s", d.traceWhy.c_str());
        feature::Off("lean-collision", d.traceWhy + ", so a lean can go through walls");
    } else {
        g.lean = std::make_unique<world::LeanTrace>(d, p.collision.radiusCm, g.cmPerUnit);
        log::Line("lean: kept out of walls by a %.1f cm sphere of the render world's traces", p.collision.radiusCm);
        feature::On("lean-collision");
    }
}

// Turns the player's view lights with the head where UpdateLightDef was found.
void InstallLightFollow(const Discovery& d, const profile::Profile& p, double lightMultiplier) {
    if (p.lacksLight) {
        log::Line("light: no light follows the head: %s", p.lacksLight->c_str());
        feature::Off("light-follow", *p.lacksLight);
    } else if (d.generation != Generation::Tech4) {
        log::Line("light: no light follows the head in id Tech 5 and later yet");
        feature::Off("light-follow", "the id Tech backend turns no light with the head in id Tech 5 and later");
    } else if (!d.updateLightDef) {
        log::Line("light: no light follows the head: %s", d.updateLightDefWhy.c_str());
        feature::Off("light-follow", d.updateLightDefWhy);
    } else if (!p.playerViewGate) {
        // A view light is matched to the view by its viewID.
        log::Line("light: no light follows the head: the profile turns the player view gate off, so the view has no viewID");
        feature::Off("light-follow", "the profile turns the player view gate off, so the view has no viewID");
    } else if (d.viewIdAt < 0) {
        log::Line("light: no light follows the head: the view's viewID was not found (%s)", d.viewIdWhy.c_str());
        feature::Off("light-follow", "the view's viewID was not found, so which light is the player's is not known: " + d.viewIdWhy);
    } else {
        world::light::Install(d, lightMultiplier);
        g.lightFollows = true;
        feature::On("light-follow");
    }
}

// The features that need no hook of their own.
void ReportFeatures(const profile::Profile& p) {
    feature::Off("head", p.lacksHead ? *p.lacksHead : "the id Tech backend does not turn the character's head");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    if (gates::ReadsAiming()) {
        feature::On("ads");
        // The aim marker overlay draws on Direct3D 9, 11 and 12 only, and
        // the id Tech backend publishes no marker.
        log::Line("marker: free look with a marker draws no marker of its own");
    } else {
        feature::Off("ads", uht::profile::AdsOff(p, "no profile says when the sights are up"));
    }
}

void HookRender(const Discovery& d) {
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(d.render), DetourFor(d), &g_original, "the render function");
    g_armed.store(true, std::memory_order_release);
    if (g_handed)
        log::Line("view: hooked the render function; the view's layout is the type tables'");
    else
        log::Line("view: hooked the render function; the pose applies once the view's layout is read off %d calls in a row",
                  ViewFitter::kStreak);
}

}  // namespace

void Install(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, view::Trackers& trackers, profile::Profile profile,
             double lightMultiplier) {
    g.d = &d;
    g.profile = std::move(profile);
    const profile::Profile& p = g.profile;
    g.cmPerUnit = 100.0 / p.unitsPerMetre;
    g.fitter = std::make_unique<ViewFitter>(ArgumentNames(d), SwapWord);
    g.applier = std::make_unique<view::PoseApplier>(trackers.Of(0));
    g.applier->SetZoomCompensation(p.zoom.enabled);
    g.applier->SetHorizonLean(p.position.horizon);
    if (p.worldSpaceYaw) view::PinWorldSpaceYaw(*p.worldSpaceYaw);

    DescribeGates(d, p);
    InstallLeanCollision(d, p);
    log::Line("units: %.4f per metre", p.unitsPerMetre);
#if defined(_WIN64)
    if (d.generation != Generation::Tech4) FindRendererCopy(d, map);
    if (g_handed) {
        g.fitter->Settle(0, g_handed->layout);
        log::Line("view: the %s argument is the view: %s", g.fitter->ChosenName().c_str(), g_handed->layout.Describe().c_str());
    }
#endif
    gates::Install(d, map, p, g.cmPerUnit);

    cameraunlock::hooks::InitializeHooksOrThrow();
    InstallLightFollow(d, p, lightMultiplier);
    const bool confined = g_copyToMatrix.has_value() && g_inhibitModelFovScale.has_value();
    if (crosshair::Install({d, map, code, p, g.cmPerUnit, confined, g_viewOrigin})) g.hud = true;
    ReportFeatures(p);
#if defined(_WIN64)
    // After the HUD's hooks, which take the layout as it is reported.
    if (g_handed) {
        world::hud::NoteViewLayout(g_handed->layout.origins, g_handed->layout.axis);
        g.fitted.store(true, std::memory_order_release);
    }
#endif
    HookRender(d);
}

}  // namespace uht::idtech::view_hook
