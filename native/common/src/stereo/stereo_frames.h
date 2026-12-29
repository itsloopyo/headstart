// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <atomic>
#include <mutex>
#include <optional>
#include <string>

#include "aim_marker_overlay.h"
#include "stereo_math.h"
#include "stereo_packing.h"
#include "stereo_settings.h"
#include "stereo_shader.h"

namespace uht::stereo {

// What a game's HUD layer holds, which is the engine's to say.
struct HudLayer {
    // The game blends in linear light (Unity's Linear colour space).
    bool linear = false;
    // The game's UI writes its cover times itself into alpha, as a (source alpha, 1 - source alpha) blend does.
    bool alphaSquared = false;
};

// One frame's 3D, decided on the thread that builds the frame.
struct Plan {
    Depth depth;
    int slot = 0;
    // The disparity of the HUD, for a part of it that is drawn with the scene, once for each eye.
    double hud = 0;
};

// The frames of a game in 3D as they are built, whichever Direct3D it draws with. The presenters below it take their
// pictures and show them.
class FramePlans {
public:
    // How many frames may be built before the first of them is shown.
    static constexpr int kSlots = 4;

    FramePlans(std::wstring settingsFile, HudLayer hud) : settings_(std::move(settingsFile)), hud_(hud) {}

    // From the next frame on. A backend that learns it only once the game draws starts with a guess.
    void HudWrites(HudLayer hud);

    // Whether the player has 3D or VR on and nothing has failed. Any thread.
    bool Wanted();
    // Whether the player has VR on. Any thread.
    bool VrOn();

    // `screenAt` is the game's own distance to what sits on the screen, before the player's PopOut.
    // Nothing is answered before the first Present either, so have that called as soon as 3D is Wanted,
    // nor once kUnpresented frames have been planned with no Present after them.
    std::optional<Plan> Begin(double screenAt);

    // Where the crosshair is in this frame's left picture, 0 to 1 from the top left, and how far off
    // what it is on is. Answers the frame's depth, which is eased for something close. Without the
    // call the crosshair is as deep as the rest of the HUD. `between`: the game draws it for an eye half way between
    // the two, and x is its place there.
    Depth AimAt(int slot, float x, float y, double distance, bool between = false);

    // Why 3D went off for good in this process, once something Direct3D refused; empty while it has not.
    std::string Failure();
    // That, from a step of the caller's own.
    void Fail(const std::string& why);

protected:
    struct Frame {
        Settings settings;
        Depth depth;
        HudLayer hud;
        bool aimed = false;
        float aimX = 0, aimY = 0;
        double aimDistance = 0;
        bool aimBetween = false;
    };
    // What the shader packs `frame` with on a screen of this size: a `whole` frame, or a flat one, which has no depth
    // and no HUD of its own.
    static ShaderConstants Constants(const Frame& frame, bool whole, int width, int height, const view::Mark& mark);

    // Any thread.
    Settings Now() { return settings_.Now(); }
    std::wstring SettingsAt() const { return settings_.File(); }
    // The render thread: a frame as it was planned.
    Frame Planned(int slot);
    // The render thread: a Present came, or none is to be counted on until the next one.
    void Presented() { unpresented_.store(0); }
    void Unpresented() { unpresented_.store(kUnpresented); }

private:
    SettingsWatch settings_;

    std::mutex lock_;  // guards the three below, which the frame's thread writes and the render thread reads
    Frame frames_[kSlots];
    std::string failure_;
    HudLayer hud_;

    // Frames planned since the last Present. Without one there is nobody to pack the pictures, and the
    // game would show its own torn apart: it may have made a swap chain that the overlay does not know.
    static constexpr int kUnpresented = 30;
    std::atomic<int> unpresented_{kUnpresented};

    // The frame's thread only.
    int next_ = 0;
    AimDistance aim_;
    ULONGLONG aimedAt_ = 0;
};

// The packing the game's own window gets.
Packing WindowPacking(const Settings& settings);

}  // namespace uht::stereo
