// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <utility>

#include "re_frame.h"

namespace uht::re {

// What [reticle.fire] camera_shot does to a shot: while held, one along the
// camera from the player's own gun starts on the view's line. A partner's and
// an enemy's guns answer through the same method and are left alone. Set on the
// game's thread; a shot asked for on another reads `held_` first.
class ShotHold {
public:
    // The gun in the player's hands, null for none. Only compared, never read.
    void SetGun(const void* gun) {
        if (gun_.exchange(gun, std::memory_order_acq_rel) != gun) Release();
    }
    // A camera shot `gun` answers, as the game makes it.
    void OnShot(const void* gun, Mat4& shot) {
        if (!gun || gun != gun_.load(std::memory_order_acquire)) return;
        const Mat4 made = shot;
        if (held_.load(std::memory_order_acquire)) MoveBack(shot, aside_);
        shot_ = made;
        seen_ = true;
    }
    // Once a frame, after the gun was asked for its line: whether the shot is
    // held to `camera`. Not without a camera shot since the last call.
    bool Hold(const Mat4& camera) {
        const bool held = std::exchange(seen_, false);
        if (held) aside_ = AsideOf(shot_, camera);
        held_.store(held, std::memory_order_release);
        return held;
    }
    void Release() {
        seen_ = false;
        held_.store(false, std::memory_order_release);
    }
    const Aside& Moved() const { return aside_; }

private:
    std::atomic<const void*> gun_{nullptr};
    std::atomic<bool> held_{false};
    Mat4 shot_{};
    bool seen_ = false;
    Aside aside_;
};

// Runs a frame's work. One that throws is not run again, so nothing would renew
// or end the hold: it is released before the throw goes on.
template <class Work>
void ReleasedOnThrow(ShotHold& hold, Work&& work) {
    try {
        work();
    } catch (...) {
        hold.Release();
        throw;
    }
}

}  // namespace uht::re
