// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

// Which thread draws the main view (view.cpp State::renderThread): the first
// to present keeps it until another that uploaded vertex constants since its
// own last Present presents while the holder has stopped presenting, or has
// drawn no city camera since it took the main view.
namespace uht::criterion::render_thread {

// A main projection this long after the last Present says the game presents
// another way (or not at all, as through a load): it keeps the pose off.
inline constexpr std::uint64_t kUnpresentedMs = 1000;
// How long a thread that has drawn no city camera since it took the main view
// keeps it from a thread that uploads vertex constants and presents.
inline constexpr std::uint64_t kNoCameraHandoverMs = 2000;

enum class Handover {
    kKeep,
    // The holder last presented over kUnpresentedMs ago.
    kQuiet,
    // The holder has drawn no city camera in the kNoCameraHandoverMs since it took the main view.
    kNoCamera,
};

// Whether a thread that uploaded vertex constants and presents at `now` takes
// the main view from its holder, which last presented at `presentedAt` (0 for
// never), took it at `since` and has drawn a city camera since then or not.
// Times are GetTickCount64 milliseconds.
inline Handover Decide(std::uint64_t now, std::uint64_t presentedAt, std::uint64_t since, bool drewCamera) {
    if (presentedAt != 0 && now > presentedAt && now - presentedAt > kUnpresentedMs) return Handover::kQuiet;
    if (!drewCamera && now > since && now - since > kNoCameraHandoverMs) return Handover::kNoCamera;
    return Handover::kKeep;
}

}  // namespace uht::criterion::render_thread
