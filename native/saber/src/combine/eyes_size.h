// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <cstdint>

#include "eyes_discovery.h"

namespace uht::saber::combine::eyes {

// The size the game draws at while a headset is on. The game makes its back buffer and every picture it draws into anew when
// its video settings change. It is made to do so here at another size. Its window and its settings stay as they are, and Windows
// fits the picture to the window.
class Size {
public:
    using Pixels = std::array<std::uint32_t, 2>;
    using SettingsFn = void(__fastcall*)(void* game);

    Size(const SizeCode& code, std::uintptr_t base) : code_(code), base_(base) {}

    // A thread of ours, before the game's own thread calls Apply: makes the hooks. Throws.
    void Make();
    void PutIn();
    // Only once the game draws at its window's size again.
    void TakeOut();

    // Any thread: the size asked for, nothing for the window's own.
    void Want(const Pixels& size) { want_ = Pack(size); }
    // Whether the game draws at a size of ours, or is about to. Any thread.
    bool Changed() const { return want_ != 0 || have_ != 0; }

    // The presenting thread: the size of the game's last frame. It makes its pictures at its window's size again by itself when
    // its video settings change.
    void Drawn(const Pixels& size);

    // The game's own thread, between two frames, in place of what it takes new settings up with.
    void Apply(void* game);

    SettingsFn applyOriginal = nullptr;

private:
    static std::uint64_t Pack(const Pixels& s) { return std::uint64_t{s[0]} << 32 | s[1]; }
    void Remake(std::uint64_t size);

    const SizeCode code_;
    const std::uintptr_t base_;
    std::atomic<std::uint64_t> want_{0}, have_{0};
    std::atomic<bool> lost_{false};
    int others_ = 0;           // frames on end at another size than ours. The presenting thread only.
    bool saidAlone_ = false;   // the game's own thread
};

}  // namespace uht::saber::combine::eyes
