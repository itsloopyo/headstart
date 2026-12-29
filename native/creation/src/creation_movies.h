// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include "creation_code.h"

namespace uht::creation {

// The game's menus and its HUD are Scaleform movies, and each keeps the part of the picture that it was given as it was
// loaded. At a headset's size they are given one of the window's shape, as wide as the picture allows and in its middle.
class Movies {
public:
    using Size = std::array<std::int32_t, 2>;
    // Scaleform's own: the size of the picture, where in it the movie is, and what a movie of ours is never asked about.
    struct Viewport {
        Size picture;
        std::array<std::int32_t, 2> at;
        Size size;
        std::array<std::uint32_t, 7> rest;
    };
    static_assert(sizeof(Viewport) == 0x34);
    using GetFn = void (*)(const void* movie, Viewport* viewport);
    using SetFn = void (*)(void* movie, const Viewport* viewport);

    Movies(const code::MovieViews& found, std::uintptr_t base)
        : get_(reinterpret_cast<GetFn>(base + found.get)),
          set_(reinterpret_cast<SetFn>(base + found.set)),
          cursor_(found.cursor ? reinterpret_cast<std::uint8_t* const*>(base + found.cursor) : nullptr),
          cursorAt_(found.cursorAt) {}

    // The thread that draws only: the size of the game's picture from now on, and of its window.
    void SizeIs(const Size& picture, const Size& window);
    // Before a movie is drawn, on whichever thread does it. One that `covers` the picture gets all of it, whatever its shape.
    void Shown(void* movie, bool covers = false);
    // Whether a movie may still be as another size left it.
    bool Changed() const { return changed_; }
    // Where the movies are in the game's picture: left, top, right and bottom. The thread that draws only.
    std::array<int, 4> Inside() const;
    // Where the pointer is in the game's picture, from where it is in the window. Any thread.
    std::array<std::int32_t, 2> Pointer(std::int32_t x, std::int32_t y);
    // The shape of the game's window, across over up.
    double Shape() const { return shape_; }
    // Across and down. Any thread.
    std::pair<float, float> Window() {
        const std::lock_guard<std::mutex> hold(lock_);
        return {static_cast<float>(window_[0]), static_cast<float>(window_[1])};
    }

private:
    // The middle of a picture that is of the window's shape.
    struct Box {
        std::array<double, 2> at, size;
    };
    Box In(const Size& picture) const;

    const GetFn get_;
    const SetFn set_;
    std::uint8_t* const* const cursor_;
    const std::uint64_t cursorAt_;
    std::atomic<bool> changed_{false};
    std::atomic<double> shape_{16.0 / 9};
    std::mutex lock_;
    Size picture_{}, window_{};
    std::vector<Size> had_;  // what the picture's size has been
};

}  // namespace uht::creation
