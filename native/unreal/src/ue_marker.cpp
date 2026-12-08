// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue_marker.h"

#include <array>
#include <cmath>

#include <cameraunlock/logging/file_log.h>

#include "aim_marker_overlay.h"

namespace uht::aim {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

}  // namespace

Marker::Marker(const ue::Discovery& discovery, const cu::Reflection& refl) : screen_(refl, discovery.processEvent) {}

void Marker::Hide() {
    if (!shown_) return;
    shown_ = false;
    view::PublishAimMarker(false, 0, 0, 0);
    log::Line("aim marker: none handed to the shared marker");
}

void Marker::Show(std::uintptr_t controller, const cu::FVector& aim, float opacity) {
    const std::array<double, 2> size = screen_.Size(controller);
    const double width = size[0], height = size[1];
    const auto at = screen_.Project(controller, aim);

    float x = 0, y = 0;
    bool visible = at && width > 0 && height > 0;
    if (visible) {
        x = static_cast<float>((*at)[0] / width * 2.0 - 1.0);
        y = static_cast<float>(1.0 - (*at)[1] / height * 2.0);
        // A mark held at the frame's edge would point where the round is not going.
        visible = std::fabs(x) <= 1.0f && std::fabs(y) <= 1.0f;
    }
    view::PublishAimMarker(visible, x, y, opacity);
    if (visible != shown_) {
        shown_ = visible;
        if (visible) log::Line("aim marker: the aim projects to %.3f, %.3f of a %.0fx%.0f view, opacity %.2f, handed to the shared marker", x, y, width, height, opacity);
        else log::Line("aim marker: the aim is out of the view, none handed to the shared marker");
    }
}

}  // namespace uht::aim
