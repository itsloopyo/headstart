// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include <cameraunlock/memory/memory_view.h>

namespace uht::ue {

// Where in the first `span` bytes at `object` the first two pointers in a row are to render targets that were taken from the
// engine's pool under `name`.
std::optional<std::size_t> FindPooledPair(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t object,
                                          std::size_t span, std::wstring_view name);

// Where an object counts what refers to it: the 32-bit field that one function in its vtable adds one to, and the second
// one after it answers. The engine declares AddRef, Release and GetRefCount in this order.
std::optional<std::int32_t> FindCount(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t object);

}  // namespace uht::ue

namespace uht::eyes {

// Unreal Engine 4 measures a view's exposure from what it was in the frame before, which it keeps in textures of the view's
// own state. Two views adapt apart, by as much as a sky that only one of them sees more of. A headset's second eye uses the
// first one's state for that, which takes a stereo pass that changes much else. Here the second state holds the first one's
// textures: each view's step starts from the same exposure.
class SharedExposure {
public:
    // The game's thread, for each frame with both eyes: their view states.
    void States(std::uintptr_t left, std::uintptr_t right);
    // The game's thread: the engine shares it by itself, or there is one view.
    void Off();
    // The renderer's thread, before it draws the frame.
    void Share(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

private:
    std::atomic<std::uintptr_t> left_{0}, right_{0};
    // The renderer's thread only.
    std::optional<std::size_t> at_;
    std::int32_t count_ = 0;
    int calls_ = 0, looks_ = 0, given_ = 0;
    bool gaveUp_ = false;
};

}  // namespace uht::eyes
