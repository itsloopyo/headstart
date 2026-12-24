// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "runtime.h"
#include "unity_engine.h"

namespace uht::unity {

// Whether a frame can have pictures drawn once it is done, for 3D and for a VR headset: every script's LateUpdate
// has to be behind it, and its end has to come. Both are places of ours in the game's player loop (WatchLoop),
// which a game that sets a loop of its own leaves out again. RequireFrameEnds comes first.
class FrameEnds {
public:
    FrameEnds(Runtime& rt, const Engine& engine) : rt_(rt), engine_(engine) {}

    // Whether this frame can. Puts the two places in the loop where they are not.
    bool Ready();
    // Whether a tick in `frame` has come before its LateUpdate, and the next is the one to begin on.
    bool Awaits(int frame) const;

    // Every script's LateUpdate has run this frame; and the frame is drawn, HUD and all.
    void LateUpdated() { lateUpdatedIn_ = engine_.FrameCount(); }
    void Drawn() { drawnIn_ = engine_.FrameCount(); }

private:
    Runtime& rt_;
    const Engine& engine_;
    // The frames the two last came in.
    int lateUpdatedIn_ = -2;
    int drawnIn_ = -2;
    unsigned long long watchAgain_ = 0;
    bool watched_ = false;
    bool saidPutBack_ = false;
};

}  // namespace uht::unity
