// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "connection.h"

// The hooks that 3D and VR take in the game. Nothing of the game is patched until the player has either on, and nothing is
// while neither is or the game is on a server that is not its own.
namespace uht::source {

struct LateHook {
    Va target = 0;
    void* detour = nullptr;
    void** original = nullptr;
    const char* what = "";
    std::function<void(const std::string& why)> without;  // it does not go in, and is not tried again
};

class LateHooks {
public:
    // `wanted` and `server` are asked on any thread. `others` hears it as 3D or VR is held back for the server's sake, and as
    // it no longer is.
    LateHooks(std::function<bool()> wanted, std::function<Server()> server, std::function<void(bool held)> others)
        : wanted_(std::move(wanted)), server_(std::move(server)), others_(std::move(others)) {}
    LateHooks(const LateHooks&) = delete;
    LateHooks& operator=(const LateHooks&) = delete;

    // Before the first Look or Check.
    void Add(LateHook hook) { hooks_.push_back(std::move(hook)); }

    // Not on the game's thread, as it looks at the player's settings: puts them in where they are to be.
    void Look() { Settle(false); }
    // The game's thread, where none of the hooked functions is at work for a frame drawn twice: takes them out where they are not to be.
    // Whether they are in. With none in there is nothing for it to look at.
    bool Check() { return In() && Settle(true); }
    bool In() const { return in_.load(std::memory_order_acquire); }

    // Any thread, once they are out: takes out hooks that went in by other hands, until the others are put in again. What
    // is not hooked at an address is left as it is, and so is all of it where the others are in.
    void AlsoOut(std::initializer_list<void*> targets);

private:
    struct Placed {
        LateHook hook;
        bool made = false, failed = false;
    };
    bool Settle(bool canTakeOut);
    void PutIn();
    void TakeOut();
    std::string Named() const;

    const std::function<bool()> wanted_;
    const std::function<Server()> server_;
    const std::function<void(bool)> others_;

    std::mutex lock_;  // guards the three below
    std::vector<LateHook> hooks_;
    std::vector<Placed> placed_;
    std::vector<void*> also_;
    std::atomic<bool> held_{false};
    std::atomic<bool> in_{false};
};

}  // namespace uht::source
