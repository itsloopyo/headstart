// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "creation_code.h"
#include "creation_profile.h"
#include <cameraunlock/memory/memory_view.h>

namespace uht::creation::reticle {

// The DisplayInfo scope is built in a buffer of this size. The game's own
// callers give it a 0x1D0-byte stack local.
constexpr std::size_t kScopeBytes = 0x260;

// Whether what the crosshair reads and writes of the scope, as found, lies
// inside that buffer: the current DisplayInfo's x, y and scales, the pending
// x and y, and the u16 dirty flags.
inline bool ScopeFits(const code::Scope& s, const code::DisplayFields& f) {
    const std::uint64_t current = std::max({f.xAt, f.yAt, f.xScaleAt, f.yScaleAt}) + sizeof(double);
    const std::uint64_t pending = std::max(f.xAt, f.yAt) + sizeof(double);
    return s.currentAt + current <= kScopeBytes && s.pendingAt + pending <= kScopeBytes &&
           s.flagsAt + sizeof(std::uint16_t) <= kScopeBytes;
}

// Detours the HUD menu's message handler, in slot `messageSlot`
// (creation_code.h FindMenuMessage), which it runs every frame it is up, to
// keep its crosshair, the clips beside it and its world markers on the clean
// aim as the view turns; the
// menu keeps its movie view at `movieAt`, read and written through the
// view's `variables` slots.
void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const profile::Reticle& cfg, int messageSlot, std::uint64_t movieAt,
             const code::MovieVariables& variables);

// Detours the crosshair class's per-frame virtual, in slot `updateSlot`, to
// move its clip, the member at `clipAt`, onto the clean aim through Scaleform's DisplayInfo
// `scope`, whose DisplayInfo keeps its doubles at `fields`, with the HUD movie
// stretched across the window or scaled uniformly.
void InstallDisplay(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const profile::ReticleDisplay& cfg, const code::Scope& scope,
                    const code::DisplayFields& fields, int updateSlot, std::uint64_t clipAt, bool hudStretched);

// After InstallDisplay: detours `sink`'s ProcessEvent to keep the last impact
// the player caused, and the hit marker class's per-frame virtual (slot
// `updateSlot`, the crosshair's) to move the
// marker by where that impact lands on the drawn view against the clean one,
// through the same DisplayInfo scope.
void InstallHitMarker(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const profile::HitMarker& cfg, int updateSlot, const code::EventSink& sink);

}  // namespace uht::creation::reticle
