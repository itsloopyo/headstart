// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

// The sizes the game leaves out of its display options, and which of them the
// player had chosen before. No game memory is touched here.
namespace uht::bondi::resolution {

// As DXGI_MODE_DESC starts: how the game keeps the modes it read from Windows.
struct Mode {
    std::uint32_t width, height, rateNumerator, rateDenominator;
};

// The game's own floor on a mode, and its tolerance on a shape.
constexpr std::uint32_t kLeastWidth = 800, kLeastHeight = 600;
constexpr float kShapeTolerance = 0.01f;

// The game writes a mode "5120x1440x240", the rate rounded to the nearest.
inline std::string Text(const Mode& m) {
    const double rate = double(m.rateNumerator) / double(m.rateDenominator);
    return std::to_string(m.width) + "x" + std::to_string(m.height) + "x" + std::to_string(std::lround(rate));
}

inline int Rate(const std::string& text) { return std::atoi(text.c_str() + text.rfind('x') + 1); }
inline std::string Size(const std::string& text) { return text.substr(0, text.rfind('x')); }

// The modes of one of `shapes` (width over height), once each.
inline std::vector<std::string> OfShapes(const Mode* modes, std::size_t count, const std::vector<float>& shapes) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < count; ++i) {
        const Mode& m = modes[i];
        if (m.width < kLeastWidth || m.height < kLeastHeight || !m.rateDenominator) continue;
        const float shape = float(m.width) / float(m.height);
        bool wanted = false;
        for (const float s : shapes) wanted = wanted || std::fabs(s - shape) <= kShapeTolerance;
        if (!wanted) continue;
        const std::string text = Text(m);
        bool listed = false;
        for (const std::string& o : out) listed = listed || o == text;
        if (!listed) out.push_back(text);
    }
    return out;
}

// What the game falls back to when the saved resolution is not in its list.
inline bool IsFallback(const std::string& text) { return text == "1280x720x60" || text == "800x600x60"; }

// The resolution to put back, or "" to leave the game's: the one the player
// had, or its size at the highest rate when the monitor has not that one now.
// Only over the game's fallback, so one picked without HeadStart stands.
inline std::string ToRestore(const std::string& chosen, const std::string& active, const std::vector<std::string>& added) {
    if (chosen.empty() || !IsFallback(active)) return {};
    std::string sameSize;
    for (const std::string& a : added) {
        if (a == chosen) return a;
        if (Size(a) == Size(chosen) && (sameSize.empty() || Rate(a) > Rate(sameSize))) sameSize = a;
    }
    return sameSize;
}

// Whether a window with a picture of this resolution, and its frame, can be
// smaller than a monitor of `width` by `height`.
inline bool FitsInAWindow(const std::string& text, long width, long height) {
    return std::atol(text.c_str()) < width && std::atol(text.c_str() + text.find('x') + 1) < height;
}

}  // namespace uht::bondi::resolution
