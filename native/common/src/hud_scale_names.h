// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string_view>

#include <cameraunlock/rendering/hud_frame.h>

// A HUD scale mode (cameraunlock-core rendering/hud_frame.h) by the name a profile
// gives it, for a game whose HUD scaling is known from a measurement rather than
// read from the running game.
namespace uht::hud {

inline constexpr const char* kScaleModeNames = "stretch, fit_height, fit_width, show_all or no_border";

inline std::optional<::cameraunlock::rendering::HudScaleMode> ScaleModeNamed(std::string_view name) {
    using M = ::cameraunlock::rendering::HudScaleMode;
    if (name == "stretch") return M::Stretch;
    if (name == "fit_height") return M::FitHeight;
    if (name == "fit_width") return M::FitWidth;
    if (name == "show_all") return M::ShowAll;
    if (name == "no_border") return M::NoBorder;
    return std::nullopt;
}

}  // namespace uht::hud
