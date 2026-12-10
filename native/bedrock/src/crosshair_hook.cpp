// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "crosshair_hook.h"

#include <windows.h>

#include <MinHook.h>

#include <cstddef>
#include <cstdint>

#include "aim_projection.h"
#include "cameraunlock/logging/file_log.h"
#include "cameraunlock/memory/safe_memory.h"
#include "aim_hold.h"
#include "feature_log.h"
#include "memory_probe.h"

namespace uht::bedrock::crosshair {
namespace {

using memory::IsWritable;

using UiBlitFn = void(__fastcall*)(void* renderer, void* screenContext, void* texture, int* rect, void* material);
using HudCursorRenderFn = void(__fastcall*)(void* self, void* uiContext, void* clientInstance, void* owner,
                                            int pass);

UiBlitFn g_originalUiBlit = nullptr;
HudCursorRenderFn g_originalHudCursorRender = nullptr;

const AimFrame* g_frame = nullptr;

// UIControl::mSize within the control the renderer is handed, read off the
// renderer's own code; 0 when it was not found.
std::uint32_t g_cursorControlSize = 0;

bool g_inCursorRender = false;

// The cursor control's size, captured from the owner the renderer is handed.
// 16x16 is the vanilla crosshair, used until the first real render.
constexpr float kDefaultCursorPixels = 16.0f;
float g_cursorSize[2] = {kDefaultCursorPixels, kDefaultCursorPixels};

// A control larger than this is not a crosshair, so the read landed somewhere
// that is not UIControl::mSize.
constexpr float kMaxPlausibleCursorPixels = 4096.0f;

// The rect the cursor renderer built, as {x, y, width, height}.
constexpr std::size_t kRectInts = 4;

// Moves the crosshair rect to where the clean aim projects into the tracked
// view. Its own fault boundary, and free of C++ objects, which __try requires.
void OffsetCursorRect(int* rect) {
    __try {
        // The renderer centred this rect as x = (screen - mSize.x) / 2, using
        // the control's size. The rect's own width is a hardcoded 16 and is
        // NOT what it centred with, so recovering the screen size from rect[2]
        // is only right when the control happens to be 16 wide.
        const float width = static_cast<float>(2 * CU_SEH_LOAD(&rect[0])) + g_cursorSize[0];
        const float height = static_cast<float>(2 * CU_SEH_LOAD(&rect[1])) + g_cursorSize[1];

        // A miss leaves the rect exactly where the game put it, which is the
        // right answer when the aim point is behind the camera: pushing it
        // through the divide would mirror the crosshair to the opposite side
        // of the screen.
        camera::AimNdc ndc;
        if (camera::ProjectAimPoint(g_frame->headMatrix, g_frame->aimMetres, g_frame->fovRadians, g_frame->aspect,
                                    ndc)) {
            CU_SEH_STORE(&rect[0], CU_SEH_LOAD(&rect[0]) + static_cast<int>(ndc.x * width * 0.5f));
            CU_SEH_STORE(&rect[1], CU_SEH_LOAD(&rect[1]) + static_cast<int>(-ndc.y * height * 0.5f));
        }
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
    }
}

void __fastcall DetourUiBlit(void* renderer, void* screenContext, void* texture, int* rect, void* material) {
    // Shared with a cubemap path, so only the call the cursor renderer makes
    // may be touched.
    if (g_inCursorRender && rect != nullptr && IsWritable(rect, kRectInts * sizeof(int))) {
        OffsetCursorRect(rect);
    }
    g_originalUiBlit(renderer, screenContext, texture, rect, material);
}

// Separate because a function holding a C++ object cannot also hold __try.
void CaptureCursorSize(const void* owner) {
    const std::uint32_t sizeOffset = g_cursorControlSize;
    if (owner == nullptr || sizeOffset == 0) {
        return;
    }
    const auto sizeField = static_cast<const unsigned char*>(owner) + sizeOffset;
    __try {
        const float x = CU_SEH_LOAD(reinterpret_cast<const float*>(sizeField));
        const float y = CU_SEH_LOAD(reinterpret_cast<const float*>(sizeField + sizeof(float)));
        if (x > 0.0f && y > 0.0f && x < kMaxPlausibleCursorPixels && y < kMaxPlausibleCursorPixels) {
            g_cursorSize[0] = x;
            g_cursorSize[1] = y;
        }
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
    }
}

void __fastcall DetourHudCursorRender(void* self, void* uiContext, void* clientInstance, void* owner, int pass) {
    CaptureCursorSize(owner);
    g_inCursorRender = true;
    // Cleared through a guard so a throw out of the renderer cannot latch it.
    // Latched true, every later call to the shared blit, including the cubemap
    // path, would get the crosshair offset and the whole HUD would shift.
    struct Guard {
        ~Guard() { g_inCursorRender = false; }
    } guard;
    g_originalHudCursorRender(self, uiContext, clientInstance, owner, pass);
}

}  // namespace

void Install(unsigned char* base, const discovery::ResolvedCode& code, const AimFrame& frame) {
    g_frame = &frame;
    g_cursorControlSize = code.CursorControlSize;
    if (code.HudCursorRender == 0 || code.UiBlit == 0) {
        uht::hold::Missing("crosshair", "the crosshair renderer was not found in this build");
        return;
    }
    void* const cursorTarget = base + code.HudCursorRender;
    void* const blitTarget = base + code.UiBlit;
    const bool hooked = MH_CreateHook(cursorTarget, reinterpret_cast<void*>(&DetourHudCursorRender),
                                      reinterpret_cast<void**>(&g_originalHudCursorRender)) == MH_OK &&
                        MH_CreateHook(blitTarget, reinterpret_cast<void*>(&DetourUiBlit),
                                      reinterpret_cast<void**>(&g_originalUiBlit)) == MH_OK &&
                        MH_EnableHook(cursorTarget) == MH_OK && MH_EnableHook(blitTarget) == MH_OK;
    if (hooked) {
        cameraunlock::logging::Line("reticle: the crosshair follows the clean aim onto what the level's pick hits");
        uht::hold::Installed("crosshair");
    } else {
        uht::hold::Missing("crosshair", "the crosshair renderer could not be hooked");
    }
    if (hooked && g_cursorControlSize == 0) {
        cameraunlock::logging::Line(
            "reticle: the control's size was not found in the renderer; the crosshair is taken as the 16x16 the "
            "renderer draws");
    }
}

}  // namespace uht::bedrock::crosshair
