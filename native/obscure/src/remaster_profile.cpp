// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "remaster.h"

namespace uht::obscure::remaster {

Settings Read(uht::profile::Reader& r) {
    Settings s;
    const toml::table* t = r.Section("remaster");
    if (!t) return s;
    if (r.Bool(*t, "enabled") == false) {
        if (r.Node(*t, "widescreen") || r.Node(*t, "anisotropy") || r.Node(*t, "fps_limit") || r.Node(*t, "atmosphere") ||
            r.Node(*t, "override_files"))
            r.Fail("[remaster] is off (enabled = false), so its other keys would do nothing");
        return {false, 0, 0, false, false};
    }
    if (const auto v = r.Bool(*t, "widescreen")) s.widescreen = *v;
    if (const auto v = r.Integer(*t, "anisotropy")) {
        if (*v < 0 || *v > kMaxAnisotropy)
            r.Fail("[remaster] anisotropy is " + std::to_string(*v) + "; it takes 0 (the game's own) to " + std::to_string(kMaxAnisotropy));
        s.anisotropy = static_cast<int>(*v);
    }
    if (const auto v = r.Integer(*t, "fps_limit")) {
        if (*v < 0 || *v > kMaxFpsLimit)
            r.Fail("[remaster] fps_limit is " + std::to_string(*v) + "; it takes 0 (no limit) to " + std::to_string(kMaxFpsLimit));
        s.fpsLimit = static_cast<int>(*v);
    }
    if (const auto v = r.Bool(*t, "atmosphere")) s.atmosphere = *v;
    if (const auto v = r.Bool(*t, "override_files")) s.overrideFiles = *v;
    return s;
}

}  // namespace uht::obscure::remaster
