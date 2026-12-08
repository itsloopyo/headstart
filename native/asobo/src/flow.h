// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

#include "classes.h"
#include "discover.h"

// The game's global flow: a stack of states (GlobalFlowStateClass_GAME,
// _PAUSE, _MENU, _LOADING and the rest), the top one the state the game is in.
//
// No global or fixed field leads to it: the GameManager_Z singleton's global
// does, but the flow's pointer turned up at +0x328, +0x4A8, +0x1528 and +0x6330
// past the manager in four runs (2026-11-12 and 2026-11-17), so it is not one
// of the manager's fields. A thread of the backend's finds the one
// CGlobalFlow_G in the game's heap by its vtable, and in it the count and
// array whose entries are all flow states.
namespace uht::asobo::flow {

class Flow {
public:
    // Starts the thread that looks for the flow. The backend keeps the Flow
    // for the life of the game, so the thread never ends.
    Flow(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti);

    // The class of the state on top of the stack ("GlobalFlowStateClass_GAME"),
    // or "" while the flow is not found, with Missing() saying why. Good for
    // the life of the Flow.
    std::string_view Current();
    std::string Missing() const;

private:
    void Run();
    bool Search();
    // The class of the top of the stack at `at` in `flow`, "" unless every
    // entry is a flow state. Good for the life of `names`.
    std::string_view Top(std::uintptr_t flow, std::uint32_t at, classes::Names& names) const;

    std::uint32_t flowVtable_ = 0;
    // The flow found and its stack's place in it (the count the u32 before),
    // published by the search's thread.
    std::atomic<std::uintptr_t> flow_{0};
    std::atomic<std::uint32_t> stack_{0};
    std::atomic<bool> searchAsked_{true};
    // The state read last, on the drawing thread.
    std::string_view last_;

    mutable std::mutex lock_;
    std::string missing_ = "the game's flow is not looked for yet";
    classes::Names drawNames_, searchNames_;
    std::thread thread_;
};

}  // namespace uht::asobo::flow
