// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// What the ways of placing the crosshair share. Points and vertices live in
// reticle_draw.cpp, the element and the GUI element in files of their own; each
// way installs its hooks through its Install below, and reticle.cpp picks one.

#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

#include "reticle.h"

namespace uht::exported::reticle::detail {

struct State {
    const BoundReticle* reticle = nullptr;
    frame::Map map;
    bool loggedMove = false, loggedScreen = false, loggedDistance = false;
    // Bit k set once CleanAim has logged kind k: 0 no cast, 1 a cast that met nothing, 2 one that hit.
    int aimKindsLogged = 0;
    unsigned long long aimLoggedAt = 0;
};

// Far enough down a direction that a lean moves its place on the screen by
// nothing.
constexpr double kInfinityCm = 1e9;

#ifdef UHT_DEV_INPUT
constexpr bool kDevLog = true;
#else
constexpr bool kDevLog = false;
#endif
extern State g;

inline float FloatOf(std::uint64_t bits) {
    float f;
    const auto low = static_cast<std::uint32_t>(bits);
    std::memcpy(&f, &low, sizeof(f));
    return f;
}

inline std::uint64_t BitsOf(float f, std::uint64_t was) {
    std::uint32_t low;
    std::memcpy(&low, &f, sizeof(low));
    return (was & 0xFFFFFFFF00000000ull) | low;
}

// An element given up on, which holds the head pose while it is still called; a
// failed element's call, so it is known to be there still; a failed element tried
// again that got through a call; the GUI element given up on, or "" once a try of it
// got through.
void NoteElementFailed(std::uintptr_t element, const std::string& why);
void NoteFailedElementCalled(std::uintptr_t element);
void NoteElementPlaced(std::uintptr_t element);
void NoteGuiFailed(const std::string& why);

// When a part given up on is tried again: after kFirstMs, doubling to 30 times that
// while it fails again within that of its last try.
struct TryAgain {
    static constexpr std::uint64_t kFirstMs = 10000;
    std::uint64_t at = 0, waitMs = 0, triedAt = 0;
    void GaveUp(std::uint64_t now) {
        constexpr std::uint64_t kLongest = 30 * kFirstMs;
        waitMs = triedAt && now - triedAt < kLongest ? (waitMs * 2 < kLongest ? waitMs * 2 : kLongest) : kFirstMs;
        at = now + waitMs;
    }
    bool Due(std::uint64_t now) const { return now >= at; }
    void Trying(std::uint64_t now) { triedAt = now; }
};

// The screen's pixels as the hook reads them; nothing, logged once, when
// they do not read.
bool Screen(const Runtime& rt, double& width, double& height);

// Where the clean aim lands in the tracked view `drawn`, as pixels from the
// middle of the screen; nothing when it is behind the eye.
std::optional<Offset> CleanAim(const view::Drawn& drawn, const Runtime& rt, double width, double height);

// Each installs its way's hooks from `firstSlot` and returns the slot after them.
int InstallGui(const BoundReticle& reticle, int firstSlot);
int InstallElement(const BoundReticle& reticle, int firstSlot);
int InstallVertices(const BoundReticle& reticle, int firstSlot);
int InstallPoints(const BoundReticle& reticle, int firstSlot);

}  // namespace uht::exported::reticle::detail
