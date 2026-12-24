// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "frame_ends.h"

#include <Windows.h>

#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "frame_hooks.h"
#include "stereo_layers.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

// How often the game's player loop is looked at while the frame's end does not come.
constexpr unsigned long long kWatchEveryMs = 1000;

}  // namespace

bool FrameEnds::Ready() {
    if (MayBegin(engine_.FrameCount(), lateUpdatedIn_, drawnIn_)) return true;
    // The first frame, or a game that has set a player loop of its own since.
    if (GetTickCount64() < watchAgain_) return false;
    watchAgain_ = GetTickCount64() + kWatchEveryMs;
    if (!WatchLoop(rt_)) return false;
    if (!std::exchange(watched_, true)) log::Line("hook: the player loop, after Initialization, after the scripts' LateUpdate and after PostLateUpdate.FinishFrameRendering");
    else if (!std::exchange(saidPutBack_, true)) log::Line("hook: the game has set a player loop of its own, so our places in it are put back");
    return false;
}

bool FrameEnds::Awaits(int frame) const { return AwaitsLateUpdate(frame, lateUpdatedIn_, drawnIn_); }

}  // namespace uht::unity
