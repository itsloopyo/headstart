// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include <cameraunlock/logging/file_log.h>

// What a game got of each feature, one line per feature as the backend sets it up.
// Headstart reads these back (crates/headstart-core/src/backend.rs) to show a game with no
// profile what it runs with and why the rest is off. The names are shared by every
// backend: head, crosshair, light-follow, lean-collision, zoom, ads, first-person, gates,
// frame-rate, fxaa.
namespace uht::feature {

inline void On(const char* name) { ::cameraunlock::logging::Line("feature: %s on", name); }

inline void Off(const char* name, const std::string& why) {
    ::cameraunlock::logging::Line("feature: %s off: %s", name, why.c_str());
}

}  // namespace uht::feature
