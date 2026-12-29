// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_movies.h"

#include <algorithm>
#include <cmath>

namespace uht::creation {

Movies::Box Movies::In(const Size& picture) const {
    const double width = picture[0], height = picture[1];
    const double shape = static_cast<double>(window_[0]) / window_[1];
    const std::array<double, 2> size = width / height > shape ? std::array{height * shape, height} : std::array{width, width / shape};
    return {{(width - size[0]) / 2, (height - size[1]) / 2}, size};
}

std::array<int, 4> Movies::Inside() const {
    if (!changed_) return {0, 0, picture_[0], picture_[1]};
    const Box box = In(picture_);
    const auto edge = [](double at) { return static_cast<int>(std::lround(at)); };
    return {edge(box.at[0]), edge(box.at[1]), edge(box.at[0] + box.size[0]), edge(box.at[1] + box.size[1])};
}

void Movies::SizeIs(const Size& picture, const Size& window) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (picture == picture_ || window[0] <= 0 || window[1] <= 0) return;
    const Size was = picture_ == Size{} ? window : picture_;
    window_ = window, picture_ = picture;
    shape_ = static_cast<double>(window[0]) / window[1];
    for (const Size& size : {was, picture})
        if (std::find(had_.begin(), had_.end(), size) == had_.end()) had_.push_back(size);
    changed_ = true;
    std::uint8_t* const cursor = cursor_ ? *cursor_ : nullptr;
    if (!cursor) return;
    // Where the pointer is, then the least and the most of it, each across and down, from the movies' own corner.
    auto* const held = reinterpret_cast<float*>(cursor + cursorAt_);
    const Box from = In(was), to = In(picture);
    for (std::size_t i = 0; i < 6; ++i) held[i] = static_cast<float>(held[i] * to.size[i % 2] / from.size[i % 2]);
}

std::array<std::int32_t, 2> Movies::Pointer(std::int32_t x, std::int32_t y) {
    // One that has left the menus is told of as -1.
    if (!changed_ || x < 0 || y < 0) return {x, y};
    const std::lock_guard<std::mutex> hold(lock_);
    const Box to = In(picture_);
    const auto at = [&](std::size_t i, std::int32_t from) { return static_cast<std::int32_t>(std::lround(to.at[i] + from * to.size[i] / window_[i])); };
    return {at(0, x), at(1, y)};
}

void Movies::Shown(void* movie, bool covers) {
    if (!changed_) return;
    const std::lock_guard<std::mutex> hold(lock_);
    Viewport view;
    get_(movie, &view);
    const bool whole = view.at == Size{} && view.size == view.picture;
    // One that was loaded at the headset's size has all of the picture.
    if (view.picture == picture_ ? whole == covers || picture_ == window_ : std::find(had_.begin(), had_.end(), view.picture) == had_.end()) return;
    const Box from = whole ? Box{{0, 0}, {static_cast<double>(view.size[0]), static_cast<double>(view.size[1])}} : In(view.picture), to = In(picture_);
    Viewport now = view;
    now.picture = picture_;
    for (std::size_t i = 0; i < 2; ++i) {
        const double scale = to.size[i] / from.size[i];
        now.at[i] = static_cast<std::int32_t>(std::lround(to.at[i] + (view.at[i] - from.at[i]) * scale));
        now.size[i] = static_cast<std::int32_t>(std::lround(view.size[i] * scale));
    }
    if (covers) now.at = {}, now.size = picture_;
    // A picture of the window's very shape: there is nothing to give.
    if (now.at == view.at && now.size == view.size && now.picture == view.picture) return;
    set_(movie, &now);
}

}  // namespace uht::creation
