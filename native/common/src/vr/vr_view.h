// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "vr_math.h"

// Where the player's head is while they stand inside the game, as HeadStart's app says it. Metres,
// radians and OpenXR's axes: x to the right, y up and z back.
namespace uht::vr {

struct Pose {
    float at[3];
    float turn[4];  // x y z w
};

// The angles to the edges of an eye's picture, left and down below zero.
struct Fov {
    float left, right, up, down;
};

// One that sees all of it, with where the eye looks in the middle.
inline Fov Centred(const Fov& f) {
    const float across = std::fmax(f.right, -f.left), up = std::fmax(f.up, -f.down);
    return {-across, across, up, -up};
}

struct Eye {
    Pose fromHead;
    Fov fov;
};

// What `Local\HeadStart.View.<the game's process id>` holds. The app writes it: the table at the top of
// crates/headstart-headset/src/vr/share.rs.
struct ViewBlock {
    static constexpr std::uint32_t kMagic = 0x31565348;  // "HSV1"
    static constexpr std::uint32_t kVersion = 2;
    static constexpr std::uint32_t kUp = 1, kTurnAt = 2, kRaiseShift = 8, kRaiseMask = 0xFFFF;
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t sequence;  // odd while the rest but `holds` is being written
    std::uint32_t flags;     // kUp: VR is up, and the game is to draw for it. kTurnAt: `turnAt` is given.
                             // From kRaiseShift on, View's `raise` in millimetres
    std::uint64_t id;        // 0 while no pose is known
    Pose head;
    Eye eyes[2];
    float panel[4];  // which way the HUD's panel is turned about the place the player stands, x y z w
    std::uint32_t width, height;  // of one eye's picture
    float turnAt;         // how far the aim goes to either side before the view turns, radians
    std::uint64_t holds;  // the handle of the picture the app is reading
};
static_assert(sizeof(ViewBlock) == 176 && offsetof(ViewBlock, head) == 24 && offsetof(ViewBlock, eyes) == 52 &&
              offsetof(ViewBlock, panel) == 140 && offsetof(ViewBlock, width) == 156 && offsetof(ViewBlock, turnAt) == 164 && offsetof(ViewBlock, holds) == 168);

// Where a HeadStart from before the setting has the view turn: DEFAULT_TURN_AT of crates/headstart-headset/src/lib.rs.
inline constexpr float kUsualTurnAt = 15 * std::numbers::pi_v<float> / 180;

struct View {
    std::uint64_t id = 0;
    Pose head{};
    // How much higher than it is `head` is, in metres, for a player who looks from higher up. The HUD's panel is where it is
    // without that: see FromPanel.
    float raise = 0;
    Eye eyes[2]{};
    float panel[4]{0, 0, 0, 1};
    std::uint32_t width = 0, height = 0;
    float turnAt = kUsualTurnAt;
};

// How far the head is to the right of, above and ahead of where the player stands, as one who faces the HUD's panel from
// there has it: what EdgesOfHud takes. `panel` is the turn of the View that has the panel.
inline Vec FromPanel(const View& view, const float (&panel)[4]) {
    const Vec at = Turned({-panel[0], -panel[1], -panel[2], panel[3]}, {view.head.at[0], view.head.at[1] - view.raise, view.head.at[2]});
    return {at[0], at[1], -at[2]};
}

// How far the aim goes to either side before the view turns with it: as far as the player has it, and never
// nearer than 15 degrees to an outside edge of the combined view. Eye rotations include display cant. The
// headset's own turn never changes where the weapon points.
inline AimLimits AimLimitsOf(const View& view) {
    constexpr float margin = std::numbers::pi_v<float> / 12;
    AimLimits limits;
    for (const Eye& eye : view.eyes) {
        const auto& q = eye.fromHead.turn;
        const auto edge = [&](float angle) {
            const Vec ray = Turned({q[0], q[1], q[2], q[3]}, {std::sin(angle), 0, -std::cos(angle)});
            return std::atan2(ray[0], -ray[2]);
        };
        limits.left = std::min(limits.left, edge(eye.fov.left) + margin);
        limits.right = std::max(limits.right, edge(eye.fov.right) - margin);
    }
    limits.left = std::max(limits.left, -view.turnAt);
    limits.right = std::min(limits.right, view.turnAt);
    return limits;
}

class ViewReader {
public:
    // The app is gone, or its runtime hangs, once the block has stood still for longer.
    static constexpr double kSilentMs = 1000;
    // How often the block is looked for while there is none.
    static constexpr double kLookMs = 250;
    // How long the app has to ask for another size without a break before a game with VR up is told of it. An engine makes all
    // it draws into again for each, and may be slow to give back what it had: Skyrim ran the PC out of memory on 150 of them.
    static constexpr double kSizeMs = 500;

    explicit ViewReader(DWORD process = GetCurrentProcessId()) : process_(process) {}
    ~ViewReader();
    ViewReader(const ViewReader&) = delete;
    ViewReader& operator=(const ViewReader&) = delete;

    // The newest View, or nothing while VR is not up. `nowMs` is a clock that only goes on. From one thread. One laid
    // out in another version is none, and is said once.
    std::optional<View> Read(double nowMs);

    // Which writing of the block the last Read found.
    std::uint32_t Sequence() const { return last_.sequence; }

    // Waits until the app has written the block again after `sequence`, for as long as `mostMs`. It writes once
    // for each of the headset's frames, so a game that draws no picture twice keeps the headset's own time.
    void Await(std::uint32_t sequence, double mostMs);

    // The handle of the picture the app is reading, 0 for none. Any thread. Between saying what the newest
    // picture is and asking this there has to be a full fence.
    std::uint64_t Holds() const;

    // The graphics card has finished a picture drawn from the View `id`, 0 for none, which the app is then told of. Any one thread.
    void Finished(std::uint64_t id) const {
        if (id && finishedOf_.exchange(id) != id) finished_.fetch_add(1);
    }
    // How many of those there have been, with those drawn from the same View as the one before left out: the headset has
    // nothing new to show in them. Any thread.
    std::uint64_t Pictures() const { return finished_.load(); }
    // How often Read has found VR on after it was not. The thread of Read.
    std::uint64_t Ups() const { return ups_; }

private:
    std::optional<View> Newest(double nowMs);
    void Settle(View& view, double nowMs);
    bool Open(double nowMs);
    bool Copy(ViewBlock& to) const;
    void Found(std::uint32_t version);

    const DWORD process_;
    HANDLE mapping_ = nullptr;
    HANDLE timer_ = nullptr;
    // What says to the app which version is read here.
    HANDLE told_ = nullptr;
    bool found_ = false, other_ = false;
    // Never closed before the end, so that the app finds the same block when it is started again.
    std::atomic<ViewBlock*> at_{nullptr};
    std::optional<double> looked_;
    ViewBlock last_{};
    bool read_ = false;
    std::optional<double> changed_;
    mutable std::atomic<std::uint64_t> finishedOf_{0}, finished_{0};
    struct Size {
        std::uint32_t width = 0, height = 0;
        bool operator==(const Size&) const = default;
    };
    // What the game was told last, and what the app has asked for since when.
    Size size_, asked_;
    double askedMs_ = 0;
    std::uint64_t ups_ = 0;
    bool up_ = false;
};

}  // namespace uht::vr
