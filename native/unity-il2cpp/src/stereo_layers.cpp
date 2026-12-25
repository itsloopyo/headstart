// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_layers.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace uht::unity {
namespace {

bool Between(float a, float b, float& middle) {
    middle = a + (b - a) / 2;
    return middle > a && middle < b;
}

bool HasDepthBeneath(const std::vector<float>& depths, const std::vector<bool>& flat, std::size_t at) {
    for (std::size_t i = 0; i < at; ++i)
        if (!flat[i] && depths[i] < depths[at]) return true;
    return false;
}

float Area(const Rect& v) { return v.width * v.height; }

bool InTheMiddle(const Rect& v) { return std::fabs(v.x + v.width / 2 - 0.5f) < 0.01f && std::fabs(v.y + v.height / 2 - 0.5f) < 0.01f; }

// The largest in the middle comes first, or the largest of all where none is.
float Rank(const Rect& v) { return Area(v) + (InTheMiddle(v) ? 1.0f : 0.0f); }

}  // namespace

StereoLayers StereoLayers::Of(const std::vector<float>& depths, const std::vector<bool>& flat) {
    StereoLayers layers;
    for (std::size_t i = 0; i < flat.size(); ++i)
        if (!flat[i]) layers.scene = i + 1;
    if (layers.scene == 0) return layers;
    const float last = depths[layers.scene - 1];
    // Unity draws cameras of one depth in an order of its own, so the split cannot go between two of
    // them: a HUD camera level with the scene is drawn with it, once for each eye.
    while (layers.scene < depths.size() && !Between(last, depths[layers.scene], layers.splitDepth)) ++layers.scene;
    if (layers.scene == depths.size()) layers.splitDepth = last + 1;
    return layers;
}

std::ptrdiff_t HudUnderScene(const std::vector<float>& depths, const std::vector<bool>& flat, float& over) {
    std::size_t last = depths.size();
    while (last > 0 && flat[last - 1]) --last;
    if (last-- == 0) return -1;
    for (std::size_t hud = last; hud-- > 0;) {
        if (!flat[hud] || depths[hud] >= depths[last] || !HasDepthBeneath(depths, flat, hud)) continue;
        if (last == depths.size() - 1) over = depths[last] + 1;
        else if (!Between(depths[last], depths[last + 1], over)) return -1;
        return static_cast<std::ptrdiff_t>(hud);
    }
    return -1;
}

bool OnePicture(const std::vector<Rect>& views) {
    const auto main = std::max_element(views.begin(), views.end(), [](const Rect& a, const Rect& b) { return Rank(a) < Rank(b); });
    if (main == views.end()) return false;
    float others = 0;
    for (auto v = views.begin(); v != views.end(); ++v) {
        const auto same = [v](const Rect& other) { return *v == other; };
        if (!InTheMiddle(*v) && !same(*main) && std::none_of(views.begin(), v, same)) others += Area(*v);
    }
    return others < 0.25f * Area(*main);
}

double EyeMove(bool flat, double across, double width, double horizon, double screenAt, double hud) {
    return 2 * (flat ? horizon - hud : horizon * screenAt) / (across * width);
}

double CanvasMove(bool flat, double across, double width, double horizon, double screenAt, double hud, double reach) {
    return flat || reach > screenAt ? 0 : 2 * (horizon * (screenAt - reach) + hud * reach) / (across * width);
}

bool IsTemporal(std::string_view kind) { return kind.starts_with("Temporal") || kind == "Taa" || kind == "STP"; }

bool DrawsAside(bool hdrp, int path) { return hdrp && path != kPlayerSettings; }

bool CoverSquared(float halfCoverLeft) {
    if (std::fabs(halfCoverLeft - 0.25f) < 0.05f) return true;
    if (std::fabs(halfCoverLeft - 0.5f) < 0.05f) return false;
    throw std::runtime_error("the UI drawn at half cover left " + std::to_string(halfCoverLeft) + " in alpha, so its layer cannot be laid over the picture");
}

}  // namespace uht::unity
