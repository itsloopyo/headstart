// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "game_screen.h"
#include "idtech_canvas.h"
#include "idtech_world_parts.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idtech::world {

using namespace parts;

namespace {

namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

// The idUi canvas crosshair (idtech_canvas.h, hud::InstallCanvas).
struct Canvas {
    hud::CanvasParts parts;
    std::unique_ptr<idt::LiveObject> screen, templatePool, viewPool;
    // The canvas id the pools are adopted by, from the screen's shape handle;
    // -1 until it is read.
    std::atomic<std::int64_t> id{-1};
    std::atomic<bool> armed{false};
    std::mutex lock;
    // Under `lock`: the columns found last, found again when either pool, the
    // matrix column or the screen's handle changes, or a crosshair stops
    // being the screen's child.
    std::uintptr_t poolAt = 0, viewAt = 0;
    canvas::Column parents, matrices;
    std::size_t capacity = 0;
    std::uint64_t screenHandle = 0;
    std::uint32_t root = 0;
    std::vector<std::uint32_t> children;
    // When the columns were last looked for and not found.
    ULONGLONG missedAt = 0;
    // What was last written into each shape's translation, and what it held
    // before the shift.
    struct Shifted {
        float wroteX, wroteY, baseX, baseY;
    };
    std::map<std::uint32_t, Shifted> shifted;
    std::string why;
    int whyChanges = 0;
    // The fields each pool's release slot zeroes; a column is used only
    // when its pool's release clears it, so the hooked release is the one
    // that frees it.
    std::set<std::int32_t> templateCleared, viewCleared;
};
Canvas g_canvas;

// Whether a change in what the canvas crosshair does is said: the first
// kWhyChanges are, so one that flips from frame to frame does not fill the log.
bool SayCanvasChange(std::string_view why) {
    constexpr int kWhyChanges = 40;
    g_canvas.why = why;
    if (g_canvas.whyChanges == kWhyChanges) return false;
    if (++g_canvas.whyChanges == kWhyChanges)
        log::Line("hud: what the canvas crosshair does changed %d times, no longer logged", kWhyChanges);
    return g_canvas.whyChanges < kWhyChanges;
}

// Said once for each distinct reason the canvas crosshair is not moved.
void CanvasWhy(std::string_view why) {
    if (why == g_canvas.why) return;
    if (SayCanvasChange(why)) log::Line("hud: the canvas crosshair is drawn where the game puts it: %s", g_canvas.why.c_str());
}

// The object the shared or weak pointer at `at` holds, through its
// idSharedPtrData.
std::uintptr_t PointedAt(std::uintptr_t at) {
    const hud::CanvasParts& p = g_canvas.parts;
    const std::uintptr_t data = g_mem.Ptr(at + static_cast<std::uintptr_t>(p.ptrData));
    return data ? g_mem.Ptr(data + static_cast<std::uintptr_t>(p.ptrObject)) : 0;
}

// The shape handle and the canvas root's handle of the first view of the
// widget at `widget`; false when they do not read.
bool CanvasHandles(std::uintptr_t widget, std::uint64_t& shape, std::uint64_t& root) {
    const hud::CanvasParts& p = g_canvas.parts;
    const std::uintptr_t list = widget + static_cast<std::uintptr_t>(p.viewsAt);
    const std::uintptr_t views = g_mem.Ptr(list + static_cast<std::uintptr_t>(p.listData));
    const std::int32_t count = g_mem.Or0<std::int32_t>(list + static_cast<std::uintptr_t>(p.listNum));
    if (!views || count < 1) return false;
    const std::uintptr_t view = PointedAt(views);
    if (!view || !g_mem.Get(view + static_cast<std::uintptr_t>(p.shapeAt), shape) || !shape) return false;
    const std::uintptr_t object = g_mem.Ptr(view + static_cast<std::uintptr_t>(p.canvasObjectAt));
    return object && g_mem.Get(object + static_cast<std::uintptr_t>(p.rootShapeAt), root) && root;
}

// The slots of the crosshairs the screen at `widget` holds that are drawn in
// its canvas.
std::vector<std::uint32_t> CanvasCrosshairs(std::uintptr_t widget, std::uint64_t screenHandle) {
    std::vector<std::uint32_t> out;
    for (std::int32_t at : g_canvas.parts.crosshairsAt) {
        const std::uintptr_t crosshair = PointedAt(widget + static_cast<std::uintptr_t>(at));
        std::uint64_t shape = 0, unused = 0;
        if (crosshair && CanvasHandles(crosshair, shape, unused) && canvas::CanvasIdOf(shape) == canvas::CanvasIdOf(screenHandle))
            out.push_back(canvas::IndexOf(shape));
    }
    return out;
}

// Whether every byte of [at, at + size) is committed read-write memory, as a
// heap allocation the game writes is; a pointer into the image or a mapping
// is never written.
bool Writable(std::uintptr_t at, std::size_t size) {
    const std::uintptr_t end = at + size;
    while (at < end) {
        MEMORY_BASIC_INFORMATION m{};
        if (!VirtualQuery(reinterpret_cast<LPCVOID>(at), &m, sizeof m) || m.State != MEM_COMMIT || m.Protect != PAGE_READWRITE) return false;
        at = reinterpret_cast<std::uintptr_t>(m.BaseAddress) + m.RegionSize;
    }
    return true;
}

// Finds the parent and matrix columns of the pools at `pool` and `view` for
// the screen at `widget`; the reason when they are not found.
std::string FindCanvasColumns(std::uintptr_t widget, std::uintptr_t pool, std::uintptr_t view, std::uint64_t screenHandle, std::uint32_t root) {
    const std::vector<std::uint32_t> children = CanvasCrosshairs(widget, screenHandle);
    // A pool's columns start at the first field its release clears (the view
    // pool's slot 4 fills the column at +0x28 in DOOMTheDarkAges.exe
    // 1.12.62.0, 0x8daa94), and an array of either holds one for each canvas
    // (both read in the game, run 11).
    constexpr std::size_t kMostPool = 0x400;
    const std::optional<std::size_t> poolSize = canvas::Stride(g_mem, pool, g_canvas.templatePool->GetShape().vtable, kMostPool);
    const std::optional<std::size_t> viewSize = canvas::Stride(g_mem, view, g_canvas.viewPool->GetShape().vtable, kMostPool);
    if (!poolSize || !viewSize) return "the canvas's pools have no neighbour of their class to measure their size by";
    const std::vector<canvas::Column> poolColumns =
        canvas::ColumnsOf(g_mem, pool, *g_canvas.templateCleared.begin(), static_cast<std::int32_t>(*poolSize));
    const std::optional<canvas::Column> parents = canvas::ParentColumn(g_mem, poolColumns, screenHandle, children);
    if (!parents)
        return "no single column of the template pool holds the screen's handle for its " + std::to_string(children.size()) + " crosshairs";
    const std::vector<canvas::Column> viewColumns =
        canvas::ColumnsOf(g_mem, view, *g_canvas.viewCleared.begin(), static_cast<std::int32_t>(*viewSize));
    const std::optional<canvas::Column> matrices = canvas::MatrixColumn(g_mem, viewColumns, root, canvas::IndexOf(screenHandle));
    if (!matrices) return "no single column of the per-view pool holds placements for the canvas root and the screen";
    if (!g_canvas.templateCleared.count(parents->at) || !g_canvas.viewCleared.count(matrices->at))
        return "the pools' release slots do not clear both the parent column's and the matrix column's pointers, so a free of them would not be seen";
    if (matrices->data % alignof(float)) return "the per-view pool's matrix column is not aligned for its floats";
    const std::size_t capacity = std::min(canvas::Capacity(poolColumns, *parents, sizeof(std::uint64_t)),
                                          canvas::Capacity(viewColumns, *matrices, canvas::kMatrixSize));
    if (capacity <= std::max(canvas::IndexOf(screenHandle), root)) return "the pools' columns have no room for the screen's and the root's slots";
    if (!Writable(matrices->data, capacity * canvas::kMatrixSize)) return "the per-view pool's matrix column is not heap memory the game writes";
    g_canvas.parents = *parents;
    g_canvas.matrices = *matrices;
    g_canvas.capacity = capacity;
    g_canvas.children = children;
    log::Line("hud: the canvas crosshair: screen shape 0x%llx, root %u, %zu crosshairs; template pool 0x%llx (0x%zx bytes) with parents at +0x%x, per-view pool 0x%llx (0x%zx bytes) with matrices at +0x%x; %zu slots",
              static_cast<unsigned long long>(screenHandle), root, children.size(), static_cast<unsigned long long>(pool), *poolSize, parents->at,
              static_cast<unsigned long long>(view), *viewSize, matrices->at, capacity);
    return {};
}

// Whether each crosshair found with the columns is still the screen's child.
bool CanvasChildrenHold() {
    for (std::uint32_t c : g_canvas.children) {
        std::uint64_t parent = 0;
        if (!g_mem.Get(g_canvas.parents.data + static_cast<std::uintptr_t>(c) * sizeof parent, parent) || parent != g_canvas.screenHandle) return false;
    }
    return true;
}

// Writes `to` at `at` only while it holds `expected`, so a value the game
// writes between our read and our write is never lost. Under `lock`, with
// the matrix column checked writable this frame.
void SwapFloat(std::uintptr_t at, float expected, float to) {
    if (expected == to) return;
    LONG e = 0, t = 0;
    std::memcpy(&e, &expected, sizeof e);
    std::memcpy(&t, &to, sizeof t);
    InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(at), t, e);
}

// Puts each shape shifted and not in `keep` (ascending) back where the game put it,
// leaving one the game has written anew as it is. Under `lock`, with the
// matrix column the one the shifts were written into, checked writable.
void PutBack(const std::vector<std::uint32_t>& keep = {}) {
    for (auto it = g_canvas.shifted.begin(); it != g_canvas.shifted.end();) {
        if (std::binary_search(keep.begin(), keep.end(), it->first)) {
            ++it;
            continue;
        }
        const std::uintptr_t at = g_canvas.matrices.data + static_cast<std::uintptr_t>(it->first) * canvas::kMatrixSize;
        SwapFloat(at + canvas::kTxAt, it->second.wroteX, it->second.baseX);
        SwapFloat(at + canvas::kTyAt, it->second.wroteY, it->second.baseY);
        it = g_canvas.shifted.erase(it);
    }
}

// Whether the columns found are still where the pools at `pool` and `view`
// point and the matrix column can still be written.
bool CanvasColumnsHold(std::uintptr_t pool, std::uintptr_t view) {
    return g_canvas.matrices.data && pool == g_canvas.poolAt && view == g_canvas.viewAt &&
           g_mem.Ptr(view + static_cast<std::uintptr_t>(g_canvas.matrices.at)) == g_canvas.matrices.data &&
           g_mem.Ptr(pool + static_cast<std::uintptr_t>(g_canvas.parents.at)) == g_canvas.parents.data &&
           Writable(g_canvas.matrices.data, g_canvas.capacity * canvas::kMatrixSize);
}

// Forgets the columns. What was shifted is put back while the pools and the
// columns are the ones it was written into; otherwise that memory is not
// known to be the canvas's any more and is left alone.
void DropCanvasColumns(std::uintptr_t pool, std::uintptr_t view) {
    if (CanvasColumnsHold(pool, view)) PutBack();
    g_canvas.shifted.clear();
    g_canvas.matrices = {};
    g_canvas.children.clear();
}

// The release reads only `this` and the resize `this` and the new capacity
// (slots 3 and 2 of both pools in DOOMTheDarkAges.exe 1.12.62.0); both
// return in eax.
using PoolReleaseFn = std::uint32_t(__fastcall*)(std::uintptr_t);
using PoolResizeFn = std::uint32_t(__fastcall*)(std::uintptr_t, std::uint32_t);
PoolReleaseFn g_templateRelease = nullptr, g_viewRelease = nullptr;
PoolResizeFn g_templateResize = nullptr, g_viewResize = nullptr;

// The game frees a pool's block of columns through its release and its
// resize. Taking `lock` in both means no frame is between its column checks
// and its writes while the block goes. The shifts are put back first, so a
// resize does not copy them into the new block, and a template pool's
// release does not leave the per-view pool's matrices shifted.
void ForgetPool(std::uintptr_t pool) {
    if (pool == g_canvas.poolAt || pool == g_canvas.viewAt) DropCanvasColumns(g_canvas.poolAt, g_canvas.viewAt);
}
std::uint32_t __fastcall TemplateReleaseDetour(std::uintptr_t pool) {
    std::lock_guard<std::mutex> lock(g_canvas.lock);
    ForgetPool(pool);
    return g_templateRelease(pool);
}
std::uint32_t __fastcall ViewReleaseDetour(std::uintptr_t pool) {
    std::lock_guard<std::mutex> lock(g_canvas.lock);
    ForgetPool(pool);
    return g_viewRelease(pool);
}
std::uint32_t __fastcall TemplateResizeDetour(std::uintptr_t pool, std::uint32_t capacity) {
    std::lock_guard<std::mutex> lock(g_canvas.lock);
    ForgetPool(pool);
    return g_templateResize(pool, capacity);
}
std::uint32_t __fastcall ViewResizeDetour(std::uintptr_t pool, std::uint32_t capacity) {
    std::lock_guard<std::mutex> lock(g_canvas.lock);
    ForgetPool(pool);
    return g_viewResize(pool, capacity);
}

// Moves `shapes` by `dx`, `dy` canvas units from where the game put them and
// puts back every other shape shifted before. Under `lock`, with the columns
// checked this frame.
void ShiftCanvas(const std::vector<std::uint32_t>& shapes, float dx, float dy) {
    PutBack(shapes);
    const std::uintptr_t data = g_canvas.matrices.data;
    for (std::uint32_t i : shapes) {
        const std::uintptr_t at = data + static_cast<std::uintptr_t>(i) * canvas::kMatrixSize;
        float tx = 0, ty = 0;
        if (!g_mem.Get(at + canvas::kTxAt, tx) || !g_mem.Get(at + canvas::kTyAt, ty)) continue;
        const auto it = g_canvas.shifted.find(i);
        const bool had = it != g_canvas.shifted.end();
        const float baseX = had ? canvas::Base(tx, it->second.wroteX, it->second.baseX) : tx;
        const float baseY = had ? canvas::Base(ty, it->second.wroteY, it->second.baseY) : ty;
        const float x = baseX + dx, y = baseY + dy;
        SwapFloat(at + canvas::kTxAt, tx, x);
        SwapFloat(at + canvas::kTyAt, ty, y);
        if (dx == 0 && dy == 0) g_canvas.shifted.erase(i);
        else g_canvas.shifted[i] = {x, y, baseX, baseY};
    }
}

bool AimStale() {
    const ULONGLONG at = AimNow().at;
    return GetTickCount64() - at > kAimStaleMs;
}

// From NoteView, and from the stale aim check with `stale`: the canvas
// crosshair moved to `aimX`, `aimY` (-1 to 1 across the drawn view, right
// and up positive), or back where the game puts it when not `shown`.
// `pictureShape` is the drawn picture's width over its height.
void PlaceCanvas(float aimX, float aimY, bool shown, double pictureShape, bool stale = false) {
    if (!g_canvas.armed.load(std::memory_order_acquire)) return;
    std::unique_lock<std::mutex> lock(g_canvas.lock, std::try_to_lock);
    if (!lock) return;
    // A frame placed since the check took the aim is left as it is.
    if (stale && !AimStale()) return;

    const std::uintptr_t screen = g_canvas.screen->Get();
    std::uint64_t screenHandle = 0, rootHandle = 0;
    if (screen && CanvasHandles(screen, screenHandle, rootHandle)) g_canvas.id.store(canvas::CanvasIdOf(screenHandle));
    const std::uintptr_t pool = g_canvas.templatePool->Get(), view = g_canvas.viewPool->Get();
    const auto drop = [&](std::string_view why) {
        DropCanvasColumns(pool, view);
        CanvasWhy(why);
    };
    if (!screen) return drop("the HUD screen widget " + g_canvas.screen->GetShape().cls + " is not found yet");
    if (!screenHandle) return drop("the screen's view has no shape handle that reads");
    if (!pool || !view) return drop("the canvas's shape pools are not found yet");
    if (!CanvasColumnsHold(pool, view) || screenHandle != g_canvas.screenHandle || !CanvasChildrenHold()) {
        DropCanvasColumns(pool, view);
        constexpr ULONGLONG kRetryMs = 1000;
        const ULONGLONG now = GetTickCount64();
        if (g_canvas.missedAt && now - g_canvas.missedAt < kRetryMs) return;
        g_canvas.poolAt = pool, g_canvas.viewAt = view, g_canvas.screenHandle = screenHandle;
        g_canvas.root = canvas::IndexOf(rootHandle);
        if (const std::string why = FindCanvasColumns(screen, pool, view, screenHandle, g_canvas.root); !why.empty()) {
            g_canvas.missedAt = now;
            return CanvasWhy(why);
        }
        g_canvas.missedAt = 0;
    }
    const std::vector<std::uint32_t> shapes = canvas::Subtree(g_mem, g_canvas.parents, g_canvas.capacity, screenHandle);
    if (shapes.empty()) {
        PutBack();
        return CanvasWhy("the template pool's parent column does not read");
    }
    const std::optional<canvas::Placement> root = canvas::PlacementAt(g_mem, g_canvas.matrices.data + static_cast<std::uintptr_t>(g_canvas.root) * canvas::kMatrixSize);
    const std::optional<canvas::Size> size = root ? canvas::RootSize(*root) : std::nullopt;
    if (!size) {
        PutBack();
        return CanvasWhy("the canvas root's matrix gives no size");
    }
    float dx = 0, dy = 0;
    if (!stale && !(pictureShape > 0 && std::isfinite(pictureShape))) {
        PutBack();
        return CanvasWhy("the view drawn gives no field of view");
    }
    if (!stale) {
        // NoteView runs for every frame drawn with a view, posed or held, so
        // this is checked again while it holds the pose.
        double screenW = 0, screenH = 0;
        ::uht::screen::GameWindowSize(screenW, screenH);
        float shiftX = 0, shiftY = 0;
        if (const std::string why = CentredHudShift(aimX, aimY, size->width, size->height, true, pictureShape, screenW, screenH, shiftX, shiftY);
            !why.empty()) {
            hold::Missing("crosshair", "the canvas crosshair has no known place: " + why);
            PutBack();
            return CanvasWhy(why);
        }
        hold::Ready("crosshair");
        if (shown) dx = shiftX, dy = shiftY;
    }
    ShiftCanvas(shapes, dx, dy);
    if (g_canvas.why != "moved" && (dx != 0 || dy != 0) && SayCanvasChange("moved")) {
        log::Line("hud: the canvas crosshair is moved onto the clean aim: %zu shapes, the canvas %.3g by %.3g units, shift %.3g %.3g",
                  shapes.size(), size->width, size->height, dx, dy);
    }
}

// The canvas keeps a shift until it is written again, so one the render
// hook stopped placing (a load, a screen with no world view) is taken out
// here once the aim is stale.
void PutBackStaleCanvas() {
    constexpr auto kEvery = std::chrono::milliseconds(100);
    for (;;) {
        std::this_thread::sleep_for(kEvery);
        if (AimStale()) PlaceCanvas(0, 0, false, 0, true);
    }
}
}  // namespace

void parts::PlaceCanvasCrosshair(float aimX, float aimY, bool shown, double pictureShape) { PlaceCanvas(aimX, aimY, shown, pictureShape); }

void hud::InstallCanvas(const Discovery& d, idt::Shape screen, idt::Shape templatePool, idt::Shape viewPool, const PoolRelease& templateRelease,
                        const PoolRelease& viewRelease, const CanvasParts& parts, double distanceCm, double cmPerUnit) {
    SetAim(d, distanceCm, cmPerUnit);
    g_canvas.parts = parts;
    g_canvas.templateCleared = templateRelease.cleared;
    g_canvas.viewCleared = viewRelease.cleared;
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(templateRelease.fn), reinterpret_cast<void*>(&TemplateReleaseDetour), reinterpret_cast<void**>(&g_templateRelease),
                                            "idUiShapePool's release");
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(viewRelease.fn), reinterpret_cast<void*>(&ViewReleaseDetour), reinterpret_cast<void**>(&g_viewRelease),
                                            "idUiShapePerViewDataPool's release");
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(templateRelease.resize), reinterpret_cast<void*>(&TemplateResizeDetour),
                                            reinterpret_cast<void**>(&g_templateResize), "idUiShapePool's resize");
    cameraunlock::hooks::InstallHookOrThrow(reinterpret_cast<void*>(viewRelease.resize), reinterpret_cast<void*>(&ViewResizeDetour), reinterpret_cast<void**>(&g_viewResize),
                                            "idUiShapePerViewDataPool's resize");
    // The game keeps a second screen object with no views (run 12); the one
    // taken is the one whose view has a shape handle.
    const auto hasHandles = [](std::uintptr_t widget) {
        std::uint64_t shape = 0, root = 0;
        return CanvasHandles(widget, shape, root);
    };
    g_canvas.screen = std::make_unique<idt::LiveObject>(g_mem, std::move(screen), hasHandles, hasHandles);
    // A pool is the one of its class whose canvas id is the screen's.
    const auto ofCanvas = [](std::int32_t idAt) {
        return [idAt](std::uintptr_t pool) {
            const std::int64_t id = g_canvas.id.load();
            return id >= 0 && g_mem.Or0<std::uint16_t>(pool + static_cast<std::uintptr_t>(idAt)) == id;
        };
    };
    const auto templateOf = ofCanvas(templateRelease.canvasIdAt), viewOf = ofCanvas(viewRelease.canvasIdAt);
    g_canvas.templatePool = std::make_unique<idt::LiveObject>(g_mem, std::move(templatePool), templateOf, templateOf);
    g_canvas.viewPool = std::make_unique<idt::LiveObject>(g_mem, std::move(viewPool), viewOf, viewOf);
    ArmAim();
    g_canvas.armed.store(true, std::memory_order_release);
    idt::StartSweeper();
    std::thread(PutBackStaleCanvas).detach();
    log::Line("hud: the canvas crosshair under %s is drawn on the clean aim %.0f m out", g_canvas.screen->GetShape().cls.c_str(), distanceCm / 100.0);
}

}  // namespace uht::idtech::world
