// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "profile_shared.h"
#include "remaster_math.h"

// The remaster pass on ObsCure's own renderer, each part switched in the
// profile's [remaster] so a player who wants the 2004 look keeps it.
namespace uht::obscure::remaster {

// The most [remaster] anisotropy and fps_limit take.
constexpr int kMaxAnisotropy = 16;
constexpr int kMaxFpsLimit = 1000;

struct Settings {
    // In fullscreen the 3D fills a wide screen and sees wider (Hor+) instead of
    // cropping, and the 2D and the HUD's item models stay 4:3 in the middle
    // with full-screen fades still covering the screen.
    bool widescreen = true;
    // Anisotropic filtering on every texture the game filters linearly; 0 keeps
    // the game's own filtering.
    int anisotropy = 16;
    // Frames per second the game is held to; 0 draws as fast as it can.
    int fpsLimit = 0;
    // A haze over the distance, drawn from the level's depth.
    bool atmosphere = true;
    // Files under the game folder's "remaster" folder take the place of the
    // packs' files of the same path (higher-resolution textures).
    bool overrideFiles = true;
};

// The profile's [remaster]: `enabled = false` turns every part off, and
// `widescreen`, `anisotropy`, `fps_limit`, `atmosphere` and `override_files` set the parts one by one. A
// profile with no [remaster] gets the defaults above.
Settings Read(uht::profile::Reader& r);

// Hooks the display; the render thread applies the rest at its next Present,
// and puts a fullscreen game in a borderless window (borderless.h) whatever
// the settings.
// Widescreen and the override files are left off, with a log line, when their
// parts of the game were not found.
void Install(const Settings& settings);

// One player's pass of a split level is about to draw into `area` of the
// target, its viewport set: the haze goes on each pass's own part (post::Pass).
// Nothing while the haze is off. Render thread.
void LevelPass(const Rect& area);

// The whole screen's 2D area while widescreen gives the game's 2D a 4:3
// column of it; nothing otherwise.
std::optional<Area> Whole();

#ifdef UHT_DEV_INPUT
// Dev builds: CameraUnlockFps.txt in `dir` (a number) sets the frame limit
// live, and every two seconds the log gets the frame rate, the game's last
// frame length, and player one's head position.
void StartDevWatch(const std::wstring& dir);
#endif

}  // namespace uht::obscure::remaster
