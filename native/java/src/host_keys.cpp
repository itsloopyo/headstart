// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "host_keys.h"

#include <cstdio>

namespace uht::java::host_keys {
namespace {

// Every digit a double holds, so Java's Double.parseDouble reads back the same value.
std::string Number(double v) {
    char text[64];
    std::snprintf(text, sizeof text, "%.17g", v);
    return text;
}

}  // namespace

std::vector<std::string> Flatten(const std::vector<std::pair<std::string, std::string>>& pairs) {
    std::vector<std::string> out;
    for (const auto& [k, v] : pairs) {
        out.push_back(k);
        out.push_back(v);
    }
    return out;
}

std::vector<std::string> ForModule(const profile::Profile& p) {
    std::vector<std::pair<std::string, std::string>> keys = p.moduleKeys;
    keys.emplace_back("reticle_distance_m", Number(p.reticle.distanceCm / 100.0));
    keys.emplace_back("head_enabled", p.head.enabled ? "true" : "false");
    keys.emplace_back("head_multiplier", Number(p.head.multiplier));
    keys.emplace_back("head_yaw_limit_deg", Number(p.head.yawLimitDeg));
    keys.emplace_back("head_up_limit_deg", Number(p.head.upLimitDeg));
    keys.emplace_back("head_down_limit_deg", Number(p.head.downLimitDeg));
    return Flatten(keys);
}

}  // namespace uht::java::host_keys
