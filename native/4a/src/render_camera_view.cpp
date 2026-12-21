// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The Redux games' camera path (view_shared.h): the render camera's update,
// the player's eye, the hud manager's hands and weapon, and the crosshair.

#include <Windows.h>
#include <intrin.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "aim_marker_overlay.h"
#include "feature_log.h"
#include "view_shared.h"

namespace uht::four_a::view {
namespace {

namespace log = ::cameraunlock::logging;

// The Redux games' render camera update (discovery.h, DiscoverRenderCamera). Its
// one caller hands it the object in rcx and a byte in edx, and tests eax after
// (metro.exe 0x6C3A3B to 0x6C3A73, 2026 Steam build).
using UpdateFn = std::uintptr_t(__fastcall*)(void* camera, std::uintptr_t flag);
using FrustumBuildFn = void(__fastcall*)(void* planes, const void* viewProjection, std::uint32_t mask);
using FrustumFinishFn = void(__fastcall*)(void* planes);

UpdateFn g_originalUpdate = nullptr;
FrustumBuildFn g_frustumBuild = nullptr;
FrustumFinishFn g_frustumFinish = nullptr;
Pipeline g_pipeline;
// The render camera object the update was first handed; any other is passed
// straight through, so the pose is stepped once a frame.
std::atomic<void*> g_camera{nullptr};
bool g_loggedOtherCamera = false;
// What waits for the layout check to be said on or off. The check runs on the render thread
// and may settle before the install hands these over, so both sides take the
// lock and whichever comes second says the lines.
std::mutex g_sayLock;
LayoutFeatures g_layoutFeatures;
enum class Layout { Unseen, Holds, Fails };
std::atomic<Layout> g_layout{Layout::Unseen};

// The player's eye (discovery.h, FindEyeGetters) copies the block's rows,
// which the update leaves head-posed, so its answers are turned back onto the
// game's own camera here. The update publishes, under the lock, the position,
// forward and right it left on the block and the two cameras it was handed. An
// eye whose forward (or right) is not those rows is left as it is: it read a
// clean row, or one torn by a write on another thread. Its position is moved
// when it is the posed one, or the block still holds the posed one (the eye
// pulls its position back along the forward when 0xFBDF2A is set); 0x6C54C0
// writes the block's position by itself.
using EyeFn = std::uintptr_t(__fastcall*)(void* entity, float* position, float* forward);
using EyeFrameFn = std::uintptr_t(__fastcall*)(void* entity, float* position, float* forward, float* right);
EyeFn g_originalEye = nullptr;
EyeFrameFn g_originalEyeFrame = nullptr;
struct EyeTurn {
    bool on = false;
    float position[3] = {}, forward[3] = {}, right[3] = {};
    // `aim` is the clean camera turned to face, from the drawn eye, what its
    // aim is on (frame.h, OnTarget).
    Camera clean{}, drawn{}, aim{};
    // The projection's m11 as the game made it and as it was drawn (GameFov),
    // 0 when the block's FOV goes unread.
    float ownM11 = 0, drawnM11 = 0;
};
SRWLOCK g_eyeLock = SRWLOCK_INIT;
EyeTurn g_eyeTurn;
// The last few head-posed positions the update left on the block, each with the
// game's own (LookDetour), under the same lock.
struct PosedPosition {
    float posed[3] = {}, clean[3] = {};
};
constexpr std::uint32_t kPosedKept = 8;
PosedPosition g_posed[kPosedKept];
std::uint32_t g_posedNext = 0;
// The thread inside a render camera update that puts the head pose on, 0 outside one.
std::atomic<DWORD> g_updating{0};
std::atomic<bool> g_loggedEyeTurned{false};

// One asker of the head-posed rows, for AwaitUpdate's lines.
struct Asker {
    const char* line;
    std::atomic<bool> loggedInUpdate{false};
    std::atomic<std::uint64_t> waitsRunOut{0};
};
Asker g_eyeAsker{"eye: the player's eye was asked for"};
Asker g_hudAsker{"hud: the hands and weapon were placed"};

enum class EyeRow { Forward, Right };

// Where the block keeps its rows (discovery.h, FindEyeGetters).
BlockRows g_rows;

const float* BlockRow(std::uint32_t row) { return reinterpret_cast<const float*>(g_context.block + row); }

bool EyeTurnFor(EyeRow row, const float* value, EyeTurn& out) {
    AcquireSRWLockShared(&g_eyeLock);
    const bool match = g_eyeTurn.on && Same3(row == EyeRow::Forward ? g_eyeTurn.forward : g_eyeTurn.right, value);
    if (match) out = g_eyeTurn;
    ReleaseSRWLockShared(&g_eyeLock);
    return match;
}

// Whether the last update left the head pose on the block. An answer that
// matches no turn while it did may have been read just before an update that
// has published since, or in the middle of one's write, and is asked for once more.
bool PoseOn() {
    AcquireSRWLockShared(&g_eyeLock);
    const bool on = g_eyeTurn.on;
    ReleaseSRWLockShared(&g_eyeLock);
    return on;
}

// Whether an update on another thread was waited out, for an eye that read the
// block's rows as they stand now: that update may have written them and not
// yet published them, and the eye is asked again. The wait is bounded in case
// that thread is waiting on one this thread holds.
bool AwaitUpdate(EyeRow row, const float* value, Asker& asker) {
    const DWORD updating = g_updating.load(std::memory_order_acquire);
    if (updating == 0) return false;
    if (!Same3(BlockRow(row == EyeRow::Forward ? g_rows.forward : g_rows.right), value)) return false;
    if (updating == GetCurrentThreadId()) {
        if (!asker.loggedInUpdate.exchange(true))
            log::Line("%s inside the camera's update, so off the head-posed rows as they stood", asker.line);
        return false;
    }
    const ULONGLONG until = GetTickCount64() + 50;
    while (g_updating.load(std::memory_order_acquire) == updating) {
        if (GetTickCount64() > until) {
            const std::uint64_t n = ++asker.waitsRunOut;
            if (n == 1 || n == 10 || n == 100 || n == 1000 || n % 10000 == 0)
                log::Line("%s while an update of the camera ran past 50 ms (%llu times), so off the rows as they stood", asker.line,
                          static_cast<unsigned long long>(n));
            return false;
        }
        SwitchToThread();
    }
    return true;
}

void LogEyeTurned(const EyeTurn& t) {
    if (g_loggedEyeTurned.load(std::memory_order_relaxed)) return;
    const double degrees = TurnDegrees(t.drawn, t.clean);
    // A turn under a degree says nothing about whether the answer was moved.
    if (degrees < 1.0 || g_loggedEyeTurned.exchange(true)) return;
    log::Line("eye: the player's eye was asked for while the head pose was on the camera; it was handed the game's own, %.1f degrees from the drawn one",
              degrees);
}

std::uintptr_t __fastcall EyeDetour(void* entity, float* position, float* forward) {
    std::uintptr_t result = g_originalEye(entity, position, forward);
    EyeTurn t;
    bool found = EyeTurnFor(EyeRow::Forward, forward, t);
    // An update that published between the two looks is matched by the second.
    if (!found && (AwaitUpdate(EyeRow::Forward, forward, g_eyeAsker) || PoseOn())) result = g_originalEye(entity, position, forward);
    if (!found) found = EyeTurnFor(EyeRow::Forward, forward, t);
    if (!found) return result;
    const bool posedPosition = Same3(position, t.position) || Same3(BlockRow(g_rows.position), t.position);
    OntoClean(t.drawn, t.clean, posedPosition ? position : nullptr, forward);
    LogEyeTurned(t);
    return result;
}

// Its call to the eye goes through EyeDetour, so only the right is turned here.
std::uintptr_t __fastcall EyeFrameDetour(void* entity, float* position, float* forward, float* right) {
    std::uintptr_t result = g_originalEyeFrame(entity, position, forward, right);
    EyeTurn t;
    bool found = EyeTurnFor(EyeRow::Right, right, t);
    if (!found && (AwaitUpdate(EyeRow::Right, right, g_eyeAsker) || PoseOn())) result = g_originalEyeFrame(entity, position, forward, right);
    if (!found) found = EyeTurnFor(EyeRow::Right, right, t);
    if (found) OntoClean(t.drawn, t.clean, nullptr, right);
    return result;
}

void PublishEye(bool moved, const Camera& clean, const Camera& drawn, const Camera& aim, float ownM11, float drawnM11) {
    AcquireSRWLockExclusive(&g_eyeLock);
    g_eyeTurn.on = moved;
    if (moved) {
        std::memcpy(g_eyeTurn.position, BlockRow(g_rows.position), sizeof(g_eyeTurn.position));
        std::memcpy(g_eyeTurn.forward, BlockRow(g_rows.forward), sizeof(g_eyeTurn.forward));
        std::memcpy(g_eyeTurn.right, BlockRow(g_rows.right), sizeof(g_eyeTurn.right));
        g_eyeTurn.clean = clean;
        g_eyeTurn.drawn = drawn;
        g_eyeTurn.aim = aim;
        g_eyeTurn.ownM11 = ownM11;
        g_eyeTurn.drawnM11 = drawnM11;
        PosedPosition& kept = g_posed[g_posedNext++ % kPosedKept];
        Copy3(kept.posed, g_eyeTurn.position);
        Copy3(kept.clean, g_eyeTurn.position);
        float forward[3];
        Copy3(forward, g_eyeTurn.forward);
        OntoClean(drawn, clean, kept.clean, forward);
    }
    ReleaseSRWLockExclusive(&g_eyeLock);
}

// What the use key takes (discovery.h, FindPickCamera). The pick's camera
// copies the block's position and forward and builds its frustum from the
// block's view, all head-posed, so the frustum's build is given the
// view-projection the clean camera would have made while the pick's camera is
// on this thread, and the position and forward are put back on the clean
// camera once it returns. It writes the forward before it builds, so the turn
// is matched there, by the forward it read.
using PickCameraFn = std::uintptr_t(__fastcall*)(void* player, void* planes, float* position, float* forward);
PickCameraFn g_originalPickCamera = nullptr;
FrustumBuildFn g_originalFrustumBuild = nullptr;
struct Pick {
    const float* forward = nullptr;
    bool turned = false;
    EyeTurn turn;
};
thread_local Pick* t_pick = nullptr;
Asker g_pickAsker{"pick: what the use key takes was looked for"};
std::atomic<bool> g_loggedPick{false};

void __fastcall FrustumBuildDetour(void* planes, const void* viewProjection, std::uint32_t mask) {
    Pick* const pick = t_pick;
    if (!pick || !EyeTurnFor(EyeRow::Forward, pick->forward, pick->turn)) {
        g_originalFrustumBuild(planes, viewProjection, mask);
        return;
    }
    alignas(16) float own[16];
    std::memcpy(own, viewProjection, sizeof(own));
    ViewProjectionOntoClean(pick->turn.drawn, pick->turn.clean, own);
    g_originalFrustumBuild(planes, own, mask);
    pick->turned = true;
}

std::uintptr_t PickOnce(Pick& pick, void* player, void* planes, float* position, float* forward) {
    pick.forward = forward;
    t_pick = &pick;
    __try {
        return g_originalPickCamera(player, planes, position, forward);
    } __finally {
        t_pick = nullptr;
    }
}

std::uintptr_t __fastcall PickCameraDetour(void* player, void* planes, float* position, float* forward) {
    Pick pick;
    std::uintptr_t result = PickOnce(pick, player, planes, position, forward);
    if (static_cast<std::uint32_t>(result) == 0) return result;
    if (!pick.turned && (AwaitUpdate(EyeRow::Forward, forward, g_pickAsker) || PoseOn()))
        result = PickOnce(pick, player, planes, position, forward);
    if (!pick.turned) return result;
    OntoClean(pick.turn.drawn, pick.turn.clean, position, forward);
    if (!g_loggedPick.load(std::memory_order_relaxed)) {
        const double degrees = TurnDegrees(pick.turn.drawn, pick.turn.clean);
        if (degrees >= 1.0 && !g_loggedPick.exchange(true))
            log::Line("pick: what the use key takes was looked for from the game's own camera, %.1f degrees from the drawn one", degrees);
    }
    return result;
}

// The hands and weapon (discovery.h, FindHudPlacement). The hud manager puts
// each item on a camera built off the block's rows, which the update left
// head-posed, so the weapon stayed put on the screen while the head turned.
// The manager's turn is looked up on its way in, as the eye's is, and its call
// of the placement gets the matrix put back on the game's aim: drawn at the
// hud's own, narrower FOV through the head-turned view, the weapon is turned by
// the arc that puts the clean aim where the world's projection puts it
// (frame.h, HudOnAim). Items placed off another item's bones follow that item.
// The manager also sways the items by how far the block's forward and position
// moved since the last frame it kept, and lags a forward behind the block's
// (discovery.h, FindHudSway). Those are kept here as the game's own camera
// left them and handed to the manager carried onto this frame's head-posed
// camera, so it sees the game's own turn and step and none of the head's. That
// holds exactly for the update's own effects (shake, bob) if it adds them in
// the camera's frame, which has not been checked.
using HudManagerFn = std::uintptr_t(__fastcall*)(void* manager, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using PlaceFn = std::uintptr_t(__fastcall*)(void* item, float* matrix, float sway);
HudManagerFn g_originalHudManager = nullptr;
PlaceFn g_originalPlace = nullptr;
std::uintptr_t g_placeReturn = 0;
const float* g_hudCamera = nullptr;
const float* g_hudScale = nullptr;
const float* g_hudItem = nullptr;
thread_local bool t_hudTurnOn = false;
thread_local EyeTurn t_hudTurn;
std::atomic<bool> g_loggedHudTurned{false}, g_loggedHudNoFov{false};
HudSway g_hudSwayAt;
bool g_haveHudSway = false;

// The manager's record (lag, forward, position) as it left it, and as the
// game's own camera would have; `manager` is 0 until one is kept.
struct SwayRecord {
    std::uintptr_t manager = 0;
    float left[9] = {}, clean[9] = {};
};
SRWLOCK g_swayLock = SRWLOCK_INIT;
SwayRecord g_sway;
std::atomic<bool> g_loggedSwayKept{false};

// Frames whose turn the manager could not be handed while the head pose was
// on: the hands and weapon are placed on the drawn view for those, and turn
// with the head. Said when it starts and when it ends, for the first, tenth,
// hundredth and thousandth time and every ten thousandth after.
std::atomic<bool> g_hudSkipping{false};
std::atomic<std::uint64_t> g_hudSkipRuns{0}, g_hudSkippedFrames{0};

bool SayRun(std::uint64_t n) { return n == 1 || n == 10 || n == 100 || n == 1000 || n % 10000 == 0; }

void NoteHudTurn(bool skipped) {
    if (skipped) g_hudSkippedFrames.fetch_add(1, std::memory_order_relaxed);
    if (g_hudSkipping.load(std::memory_order_relaxed) == skipped || g_hudSkipping.exchange(skipped) == skipped) return;
    const std::uint64_t frames = g_hudSkippedFrames.load(std::memory_order_relaxed);
    if (skipped) {
        const std::uint64_t n = g_hudSkipRuns.fetch_add(1) + 1;
        if (SayRun(n))
            log::Line("hud: the hands and weapon were left on the drawn view, turning with the head, since the camera's turn for this frame "
                      "was not found while the head pose was on (%llu times, %llu frames in all)",
                      static_cast<unsigned long long>(n), static_cast<unsigned long long>(frames));
    } else if (SayRun(g_hudSkipRuns.load())) {
        log::Line("hud: the hands and weapon are back on the game's aim (%llu frames left on the drawn view in all)",
                  static_cast<unsigned long long>(frames));
    }
}

void ReadSway(std::uint8_t* manager, float (&out)[9]) {
    std::memcpy(out, manager + g_hudSwayAt.lag, 12);
    std::memcpy(out + 3, manager + g_hudSwayAt.forward, 12);
    std::memcpy(out + 6, manager + g_hudSwayAt.position, 12);
}

void WriteSway(std::uint8_t* manager, const float (&in)[9]) {
    std::memcpy(manager + g_hudSwayAt.lag, in, 12);
    std::memcpy(manager + g_hudSwayAt.forward, in + 3, 12);
    std::memcpy(manager + g_hudSwayAt.position, in + 6, 12);
}

std::uintptr_t __fastcall HudManagerDetour(void* manager, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4) {
    const float* const forward = BlockRow(g_rows.forward);
    bool found = EyeTurnFor(EyeRow::Forward, forward, t_hudTurn);
    if (!found && AwaitUpdate(EyeRow::Forward, forward, g_hudAsker)) found = EyeTurnFor(EyeRow::Forward, forward, t_hudTurn);
    t_hudTurnOn = found;
    // No turn found while the pose is on: the block's rows are head-posed by
    // an amount not known here, so the items are placed on the drawn view and
    // the record is neither handed in nor kept, and the manager reads it as
    // it would with no fix this one frame.
    bool posedUnknown = false;
    if (!found) {
        AcquireSRWLockShared(&g_eyeLock);
        posedUnknown = g_eyeTurn.on;
        ReleaseSRWLockShared(&g_eyeLock);
    }
    NoteHudTurn(posedUnknown);
    if (!g_haveHudSway) {
        const std::uintptr_t result = g_originalHudManager(manager, a2, a3, a4);
        t_hudTurnOn = false;
        return result;
    }
    auto* const fields = static_cast<std::uint8_t*>(manager);
    float record[9];
    ReadSway(fields, record);
    AcquireSRWLockExclusive(&g_swayLock);
    // A record the manager has not changed since it last ran is the one kept
    // here, and goes in carried onto this frame's camera. One it has (its
    // first frame, a frame not kept, or the game set it) is left as it is.
    const bool kept = !posedUnknown && g_sway.manager == reinterpret_cast<std::uintptr_t>(manager) &&
                      std::memcmp(record, g_sway.left, sizeof(record)) == 0;
    if (kept) std::memcpy(record, g_sway.clean, sizeof(record));
    if (posedUnknown) g_sway.manager = 0;
    ReleaseSRWLockExclusive(&g_swayLock);
    if (kept && found) CarryHudRecord(t_hudTurn.clean, t_hudTurn.drawn, record);
    if (kept) WriteSway(fields, record);
    const std::uintptr_t result = g_originalHudManager(manager, a2, a3, a4);
    if (!posedUnknown) {
        float left[9];
        ReadSway(fields, left);
        std::memcpy(record, left, sizeof(record));
        if (found) CarryHudRecord(t_hudTurn.drawn, t_hudTurn.clean, record);
        AcquireSRWLockExclusive(&g_swayLock);
        g_sway.manager = reinterpret_cast<std::uintptr_t>(manager);
        std::memcpy(g_sway.left, left, sizeof(left));
        std::memcpy(g_sway.clean, record, sizeof(record));
        ReleaseSRWLockExclusive(&g_swayLock);
    }
    if (kept && found && !g_loggedSwayKept.exchange(true))
        log::Line("hud: the hud manager's record of the last camera was kept off the game's own camera and handed to it on the head-posed one");
    t_hudTurnOn = false;
    return result;
}

void PlaceOnAim(const EyeTurn& t, float* matrix) {
    if (t.ownM11 <= 0 || t.drawnM11 <= 0) {
        if (!g_loggedHudNoFov.exchange(true))
            log::Line("hud: the camera block's FOV goes unread, so the hands and weapon are left on the drawn view");
        return;
    }
    const double hudFov = *g_hudCamera * *g_hudScale * *g_hudItem * VerticalFovDeg(t.ownM11);
    const double hudM11 = 1.0 / std::tan(hudFov * ::cameraunlock::camera::fov::kHalfDegToRad);
    // tan(world FOV / 2) / tan(hud FOV / 2), the world as drawn.
    const double tanRatio = hudM11 / t.drawnM11;
    HudOnAim(t.aim, t.drawn, tanRatio, matrix);
    if (!g_loggedHudTurned.load(std::memory_order_relaxed)) {
        const double degrees = TurnDegrees(t.drawn, t.clean);
        if (degrees >= 1.0 && !g_loggedHudTurned.exchange(true))
            log::Line("hud: the hands and weapon were placed on the game's aim, %.1f degrees from the drawn view, at a hud FOV of %.1f against the view's %.1f",
                      degrees, hudFov, VerticalFovDeg(t.drawnM11));
    }
}

std::uintptr_t __fastcall PlaceDetour(void* item, float* matrix, float sway) {
    if (t_hudTurnOn && reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == g_placeReturn) PlaceOnAim(t_hudTurn, matrix);
    return g_originalPlace(item, matrix, sway);
}

// The crosshair (discovery.h, FindCrosshair). Its draw puts the ticks round
// the middle of the UI whatever the view, so for each tick's own call of the
// element draw the viewport is moved by where the drawn view puts the clean
// aim, and put back after. Moving the tick instead would lose it at 32:9 once
// it left the middle third the UI's viewport covers there. The update works the
// move out on each frame it poses; a frame it leaves clean leaves the ticks
// where the game puts them.
using ElementDrawFn = std::uintptr_t(__fastcall*)(void* element, float alpha, std::uintptr_t a3, float a4, std::uintptr_t a5,
                                                  std::uintptr_t a6, std::uintptr_t a7);
using SetViewportFn = void(__fastcall*)(void* context, std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height, float minDepth,
                                        float maxDepth);
ElementDrawFn g_originalElementDraw = nullptr;
SetViewportFn g_setViewport = nullptr;
std::uint8_t* g_viewportContext = nullptr;
Crosshair g_crosshair;
enum class Aim { Middle, Shifted, Behind };
SRWLOCK g_shiftLock = SRWLOCK_INIT;
Aim g_aim = Aim::Middle;
ScreenShift g_shift{};
std::atomic<bool> g_loggedShifted{false}, g_loggedBehind{false};

void PublishCrosshair(Aim aim, ScreenShift shift) {
    AcquireSRWLockExclusive(&g_shiftLock);
    g_aim = aim;
    g_shift = shift;
    ReleaseSRWLockExclusive(&g_shiftLock);
}

bool IsCrosshairTick(std::uintptr_t ret) {
    for (const std::uint32_t r : g_crosshair.returns)
        if (ret == g_context.base + r) return true;
    return false;
}

// Runs `draw`, a draw of the UI's, with the viewport moved onto the clean aim,
// or not at all when that is not on the screen.
template <class Draw>
void DrawOnAim(const char* what, std::atomic<bool>& loggedShifted, std::atomic<bool>& loggedBehind, Draw draw) {
    AcquireSRWLockShared(&g_shiftLock);
    const Aim aim = g_aim;
    const ScreenShift shift = g_shift;
    ReleaseSRWLockShared(&g_shiftLock);
    if (aim == Aim::Middle) {
        draw();
        return;
    }
    if (aim == Aim::Behind) {
        if (!loggedBehind.exchange(true)) log::Line("%s: the clean aim is behind the drawn view or far off the screen, so it is not drawn", what);
        return;
    }
    const Viewport ui = *reinterpret_cast<const Viewport*>(g_viewportContext + g_crosshair.viewport);
    const Viewport moved = Moved(ui, shift);
    __try {
        g_setViewport(g_viewportContext, moved.x, moved.y, moved.width, moved.height, 0.0f, 1.0f);
        draw();
    } __finally {
        g_setViewport(g_viewportContext, ui.x, ui.y, ui.width, ui.height, 0.0f, 1.0f);
    }
    if (!loggedShifted.load(std::memory_order_relaxed) && (moved.x != ui.x || moved.y != ui.y) && !loggedShifted.exchange(true))
        log::Line("%s: drawn on the clean aim, %d across and %d down in pixels, in a UI %d by %d at %d %d", what, moved.x - ui.x, moved.y - ui.y,
                  ui.width, ui.height, ui.x, ui.y);
}

std::uintptr_t __fastcall ElementDrawDetour(void* element, float alpha, std::uintptr_t a3, float a4, std::uintptr_t a5, std::uintptr_t a6,
                                            std::uintptr_t a7) {
    if (!IsCrosshairTick(reinterpret_cast<std::uintptr_t>(_ReturnAddress()))) return g_originalElementDraw(element, alpha, a3, a4, a5, a6, a7);
    std::uintptr_t result = 0;
    DrawOnAim("crosshair", g_loggedShifted, g_loggedBehind, [&] { result = g_originalElementDraw(element, alpha, a3, a4, a5, a6, a7); });
    return result;
}

// The use prompt (discovery.h, FindUsePrompt), which the game draws in the
// crosshair's place, moved with it.
using PromptDrawFn = std::uintptr_t(__fastcall*)(void* widget, float alpha, std::uintptr_t held, std::uintptr_t a4);
PromptDrawFn g_originalPromptDraw = nullptr;
std::atomic<bool> g_loggedPromptShifted{false}, g_loggedPromptBehind{false};

std::uintptr_t __fastcall PromptDrawDetour(void* widget, float alpha, std::uintptr_t held, std::uintptr_t a4) {
    std::uintptr_t result = 0;
    DrawOnAim("use prompt", g_loggedPromptShifted, g_loggedPromptBehind, [&] { result = g_originalPromptDraw(widget, alpha, held, a4); });
    return result;
}

// How far away what the aim is on is (discovery.h, FindLookRay). The shot goes
// from the clean eye along the clean aim, so from a leaned eye it lands on the
// crosshair and in line with the gun only when both point at what it hits. The
// ray is cast once a game tick on the game's thread; a point older than a
// quarter of a second is one the game has stopped looking for.
using LookFn = std::uintptr_t(__fastcall*)(void* player, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4);
using SteadyClock = std::chrono::steady_clock;
LookFn g_originalLook = nullptr;
LookRay g_look;
SRWLOCK g_lookLock = SRWLOCK_INIT;
float g_lookedAt[3] = {};
SteadyClock::time_point g_lookedWhen{};
// Only the thread that builds the view touches these.
double g_aimReciprocal = 0;
SteadyClock::time_point g_aimStepped{};
bool g_loggedAimDepth = false;

// The position the hud manager keeps, where the ray starts from at times; null when there is none to read.
float* HudOrigin() {
    if (!g_look.holder) return nullptr;
    const std::uintptr_t holder = *reinterpret_cast<const std::uintptr_t*>(g_context.base + g_look.holder);
    const std::uintptr_t object = holder ? *reinterpret_cast<const std::uintptr_t*>(holder + g_look.object) : 0;
    return object ? reinterpret_cast<float*>(object + g_look.origin) : nullptr;
}

// Whether `at` is a position the head pose was on, with the game's own in `clean`.
bool PosedAt(const float* at, float (&clean)[3]) {
    AcquireSRWLockShared(&g_eyeLock);
    bool match = false;
    for (std::uint32_t i = 0; i < kPosedKept && !match; ++i)
        if (i < g_posedNext && Same3(g_posed[i].posed, at)) Copy3(clean, g_posed[i].clean), match = true;
    ReleaseSRWLockShared(&g_eyeLock);
    return match;
}

// The ray writes its point's whole row or, returning early, none of it, so the
// row's fourth float, which no point has a use for, is marked to tell. The hud
// manager's position is the game's own while the ray is cast, and as the
// manager left it after.
std::uintptr_t __fastcall LookDetour(void* player, std::uintptr_t a2, std::uintptr_t a3, std::uintptr_t a4) {
    constexpr std::uint32_t kUnwritten = 0x5A3CC3A5;
    auto* const point = reinterpret_cast<float*>(static_cast<std::uint8_t*>(player) + g_look.point);
    auto* const fourth = reinterpret_cast<std::uint32_t*>(point + 3);
    float* const origin = HudOrigin();
    float posed[3], clean[3];
    if (origin) Copy3(posed, origin);
    const bool started = origin && PosedAt(posed, clean);
    const std::uint32_t was = *fourth;
    bool written = false;
    std::uintptr_t result = 0;
    __try {
        if (started) Copy3(origin, clean);
        *fourth = kUnwritten;
        result = g_originalLook(player, a2, a3, a4);
    } __finally {
        written = *fourth != kUnwritten;
        if (!written) *fourth = was;
        if (started && Same3(origin, clean)) Copy3(origin, posed);
    }
    if (!written) return result;
    AcquireSRWLockExclusive(&g_lookLock);
    Copy3(g_lookedAt, point);
    g_lookedWhen = SteadyClock::now();
    ReleaseSRWLockExclusive(&g_lookLock);
    return result;
}

double AimDepth(const Camera& clean, const Camera& drawn) {
    if (!g_originalLook) return 0;
    float point[3];
    AcquireSRWLockShared(&g_lookLock);
    std::memcpy(point, g_lookedAt, sizeof(point));
    const SteadyClock::time_point when = g_lookedWhen;
    ReleaseSRWLockShared(&g_lookLock);
    const SteadyClock::time_point now = SteadyClock::now();
    const double target = now - when < std::chrono::milliseconds(250) ? AimReciprocal(clean, point) : 0;
    const double seconds = std::chrono::duration<double>(now - g_aimStepped).count();
    g_aimStepped = now;
    g_aimReciprocal = EaseReciprocal(g_aimReciprocal, target, seconds);
    if (target > 0 && !g_loggedAimDepth) {
        double lean = 0;
        for (int i = 0; i < 3; ++i) lean += (double(drawn.position[i]) - clean.position[i]) * (double(drawn.position[i]) - clean.position[i]);
        lean = std::sqrt(lean);
        if (lean >= 0.02) {
            g_loggedAimDepth = true;
            log::Line("aim: the eye is %.1f cm off the game's own and its look ray met the world %.2f m away; the crosshair and the gun are pointed at that",
                      lean * 100, 1.0 / target);
        }
    }
    return g_aimReciprocal;
}

void Multiply(const float (&a)[16], const float (&b)[16], float (&out)[16]) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + a[r * 4 + 3] * b[12 + c];
}

// The block's view (+0x40), projection (+0x80) and view-projection (+0xC0),
// checked on the first perspective projection the update writes: discovery
// takes the layout from Metro Exodus's, and a block that is laid out otherwise
// keeps its FOV unread rather than scaled in the wrong place.
void SayPart(const char* part, bool declared, const std::string& why) {
    if (declared && why.empty()) uht::hold::Installed(part);
    else if (declared) uht::hold::Missing(part, why);
    else if (why.empty()) feature::On(part);
    else feature::Off(part, why);
}

void SayLayout(const LayoutFeatures& f, bool holds) {
    const std::string layout = "the camera block's view-projection is not its view times the projection read, so ";
    const std::string look = "discovery did not find the game's look ray, so ";
    if (f.zoom && holds) feature::On("zoom");
    else if (f.zoom) feature::Off("zoom", layout + "the FOV goes unread");
    if (f.weaponView)
        SayPart("weapon-view", f.weaponDeclared,
                !holds ? layout + "the hud's FOV is unknown" + (f.weaponDeclared ? "" : " and the hands and weapon turn with the head")
                : !f.depth ? look + "with the head leaned the gun points to the side of a near target"
                           : "");
    if (f.crosshair)
        SayPart("crosshair", f.crosshairDeclared,
                !holds ? layout + "the crosshair stays in the middle of the screen"
                : !f.depth ? look + "with the head leaned the crosshair is to the side of a near target"
                           : "");
    if (f.prompt && holds) feature::On("use-prompt");
    else if (f.prompt) feature::Off("use-prompt", layout + "the use prompt stays in the middle of the screen");
}

// Checked again on every update until it holds, so a layout that fails on one
// update and holds on a later one lets the weapon view's hold go.
bool LayoutHolds(std::uint8_t* block) {
    const Layout was = g_layout.load();
    if (was == Layout::Holds) return true;
    float view[16], projection[16], viewProjection[16], product[16];
    std::memcpy(view, block + kBlockView, sizeof(view));
    std::memcpy(projection, block + kBlockProjection, sizeof(projection));
    std::memcpy(viewProjection, block + kBlockViewProjection, sizeof(viewProjection));
    if (!(projection[kM11Index] > 0) || projection[11] != 1.0f || projection[15] != 0.0f) return false;  // no perspective projection yet
    Multiply(view, projection, product);
    bool same = true;
    for (int i = 0; i < 16; ++i) same = same && std::fabs(product[i] - viewProjection[i]) <= 1e-3f * (1.0f + std::fabs(viewProjection[i]));
    if (!same && was == Layout::Fails) return false;
    if (same) log::Line("view: the camera block's view-projection is its view times its projection; GameFov and zoom read the projection at +0x80");
    else log::Line("view: the camera block's +0xC0 is not its +0x40 times its +0x80, so the FOV goes unread and GameFov is not drawn");
    std::lock_guard<std::mutex> lock(g_sayLock);
    g_layout = same ? Layout::Holds : Layout::Fails;
    SayLayout(g_layoutFeatures, same);
    return same;
}

std::uintptr_t __fastcall UpdateDetour(void* camera, std::uintptr_t flag) {
    void* expected = nullptr;
    if (g_camera.compare_exchange_strong(expected, camera)) log::Line("view: the render camera object is at %p", camera);
    else if (expected != camera) {
        if (!g_loggedOtherCamera) {
            g_loggedOtherCamera = true;
            log::Line("view: the render camera's update was handed a second object (%p after %p); it is left alone", camera, expected);
        }
        return g_originalUpdate(camera, flag);
    }
    auto* const object = static_cast<std::uint8_t*>(camera);
    float* const position = reinterpret_cast<float*>(object + g_pipeline.cameraPosition);
    float* const forward = reinterpret_cast<float*>(object + g_pipeline.cameraForward);
    float* const up = reinterpret_cast<float*>(object + g_pipeline.cameraUp);
    const Camera clean = Handed(position, forward, up);
    if (!BasisHolds(clean)) {
        PublishEye(false, clean, clean, clean, 0, 0);
        PublishCrosshair(Aim::Middle, {});
        return g_originalUpdate(camera, flag);
    }
    Held held;
    SharedView v;
    const SharedView start = ToShared(clean);
    const bool moved = PoseView(start, VerticalFovDeg(g_projection.own11), v, held);
    const Camera drawn = ToEngine(v, clean);
    // The update builds the block, its frustum included, from these fields with
    // the camera's effects added. Its caller holds the camera object's lock,
    // which the copier also takes, and the game's own camera is back in them
    // before the lock is let go.
    if (moved) {
        LogReaching();
        g_updating.store(GetCurrentThreadId(), std::memory_order_release);
        Copy3(position, drawn.position);
        Copy3(forward, drawn.forward);
        Copy3(up, drawn.up);
    }
    const std::uintptr_t result = g_originalUpdate(camera, flag);
    if (moved) {
        Copy3(position, clean.position);
        Copy3(forward, clean.forward);
        Copy3(up, clean.up);
    }
    auto* const block = reinterpret_cast<std::uint8_t*>(g_context.block);
    if (!g_context.projectionM11 || !LayoutHolds(block)) {
        PublishEye(moved, clean, drawn, clean, 0, 0);
        PublishCrosshair(Aim::Middle, {});
        g_updating.store(0, std::memory_order_release);
        uht::view::PublishAimMarker(g_context.applier->MarkerOpacity(), start.rotation, v.rotation, {0, true});
        return result;
    }
    // GameFov scales the projection after the update and makes the
    // view-projection and frustum again through the engine's own routines; the
    // update writes nothing else from the projection into the block (its stores
    // past +0x100 are the frustum and values it writes before it builds the
    // projection, metro.exe 0x6C47F9 to 0x6C4948). What it had is kept, so a call
    // that leaves the projection as GameFov left it is not scaled twice.
    float* const projection = reinterpret_cast<float*>(block + kBlockProjection);
    float m00 = projection[0], m11 = projection[kM11Index];
    g_projection.GameOwn(m00, m11);
    const double gameFov = VerticalFovDeg(m11);
    const float scale = FovScale(gameFov, held);
    projection[0] = m00 * scale;
    projection[kM11Index] = m11 * scale;
    g_projection = {m00, m11, projection[0], projection[kM11Index]};
    if (scale != 1.0f) {
        float view[16], scaled[16], viewProjection[16];
        std::memcpy(view, block + kBlockView, sizeof(view));
        std::memcpy(scaled, projection, sizeof(scaled));
        Multiply(view, scaled, viewProjection);
        std::memcpy(block + kBlockViewProjection, viewProjection, sizeof(viewProjection));
        g_frustumBuild(block + g_pipeline.frustum, block + kBlockViewProjection, g_pipeline.frustumMask);
        g_frustumFinish(block + g_pipeline.frustum);
    }
    const Camera aim = OnTarget(clean, drawn, AimDepth(clean, drawn));
    PublishEye(moved, clean, drawn, aim, m11, projection[kM11Index]);
    ScreenShift shift{};
    if (!moved) PublishCrosshair(Aim::Middle, {});
    else if (CrosshairShift(aim, drawn, projection[0], projection[kM11Index], shift))
        PublishCrosshair(Aim::Shifted, shift);
    else PublishCrosshair(Aim::Behind, {});
    g_updating.store(0, std::memory_order_release);
    // The opt-in free look marker (FreeLookMarker) marks the clean aim, which
    // the shot follows here; it has not been looked at in a Redux game.
    uht::view::PublishAimMarker(g_context.applier->MarkerOpacity(), start.rotation, v.rotation, {gameFov > 0 ? 1.0 / projection[kM11Index] : 0, true});
    return result;
}

}  // namespace

void InstallRenderCamera(const Resolved& resolved, std::uintptr_t moduleBase) {
    g_pipeline = resolved.pipeline;
    g_rows = resolved.rows;
    g_frustumBuild = reinterpret_cast<FrustumBuildFn>(moduleBase + resolved.pipeline.frustumBuild);
    g_frustumFinish = reinterpret_cast<FrustumFinishFn>(moduleBase + resolved.pipeline.frustumFinish);
    // The eye first, so no shot is fired from a head-posed one.
    Hook(moduleBase + resolved.eye.eye, reinterpret_cast<void*>(&EyeDetour), reinterpret_cast<void**>(&g_originalEye), "the player's eye");
    Hook(moduleBase + resolved.eye.frame, reinterpret_cast<void*>(&EyeFrameDetour), reinterpret_cast<void**>(&g_originalEyeFrame),
         "the player's eye and its right");
    log::Line("view: made the hook on the player's eye at RVA 0x%X and RVA 0x%X; they hand out the game's own camera", resolved.eye.eye, resolved.eye.frame);
    if (resolved.pick.camera) {
        Hook(moduleBase + resolved.pipeline.frustumBuild, reinterpret_cast<void*>(&FrustumBuildDetour),
             reinterpret_cast<void**>(&g_originalFrustumBuild), "the frustum's build");
        Hook(moduleBase + resolved.pick.camera, reinterpret_cast<void*>(&PickCameraDetour), reinterpret_cast<void**>(&g_originalPickCamera),
             "the use pick's camera");
        log::Line("view: made the hook on the use pick's camera at RVA 0x%X; what the use key takes is looked for from the game's own camera",
                  resolved.pick.camera);
    }
    if (resolved.hud.manager) {
        g_placeReturn = moduleBase + resolved.hud.placeReturn;
        g_hudCamera = reinterpret_cast<const float*>(moduleBase + resolved.hudFov.camera);
        g_hudScale = reinterpret_cast<const float*>(moduleBase + resolved.hudFov.scale);
        g_hudItem = reinterpret_cast<const float*>(moduleBase + resolved.hudFov.item);
        g_hudSwayAt = resolved.hudSway;
        g_haveHudSway = resolved.hudSway != HudSway{};
        Hook(moduleBase + resolved.hud.place, reinterpret_cast<void*>(&PlaceDetour), reinterpret_cast<void**>(&g_originalPlace),
             "the hud item's placement");
        Hook(moduleBase + resolved.hud.manager, reinterpret_cast<void*>(&HudManagerDetour), reinterpret_cast<void**>(&g_originalHudManager),
             "the hud manager's update");
        log::Line("view: made the hook on the hud manager at RVA 0x%X and its items' placement at RVA 0x%X; the hands and weapon stay on the game's aim",
                  resolved.hud.manager, resolved.hud.place);
    }
    if (!resolved.crosshair.returns.empty()) {
        g_crosshair = resolved.crosshair;
        g_setViewport = reinterpret_cast<SetViewportFn>(moduleBase + resolved.crosshair.setViewport);
        g_viewportContext = reinterpret_cast<std::uint8_t*>(moduleBase + resolved.crosshair.context);
        Hook(moduleBase + resolved.crosshair.elementDraw, reinterpret_cast<void*>(&ElementDrawDetour),
             reinterpret_cast<void**>(&g_originalElementDraw), "the UI's element draw");
        log::Line("view: made the hook on the UI's element draw at RVA 0x%X; the crosshair's ticks are drawn on the game's aim",
                  resolved.crosshair.elementDraw);
    }
    if (resolved.look.look) {
        g_look = resolved.look;
        Hook(moduleBase + resolved.look.look, reinterpret_cast<void*>(&LookDetour), reinterpret_cast<void**>(&g_originalLook), "the look ray");
        log::Line("view: made the hook on the look ray at RVA 0x%X", resolved.look.look);
    }
    if (resolved.prompt.draw) {
        Hook(moduleBase + resolved.prompt.draw, reinterpret_cast<void*>(&PromptDrawDetour), reinterpret_cast<void**>(&g_originalPromptDraw),
             "the use prompt's draw");
        log::Line("view: made the hook on the use prompt's draw at RVA 0x%X; it is drawn on the game's aim", resolved.prompt.draw);
    }
    Hook(moduleBase + resolved.pipeline.viewBuilder, reinterpret_cast<void*>(&UpdateDetour), reinterpret_cast<void**>(&g_originalUpdate),
         "the render camera's update");
    log::Line("view: made the hook on the render camera's update at RVA 0x%X for the camera block at RVA 0x%X", resolved.pipeline.viewBuilder,
              resolved.pipeline.cameraBlock);
}

void SayOnLayoutCheck(const LayoutFeatures& features) {
    std::lock_guard<std::mutex> lock(g_sayLock);
    g_layoutFeatures = features;
    if (const Layout layout = g_layout.load(); layout != Layout::Unseen) SayLayout(features, layout == Layout::Holds);
}

}  // namespace uht::four_a::view
