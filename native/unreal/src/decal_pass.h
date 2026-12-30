// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>

#include <cameraunlock/memory/memory_view.h>
#include <cameraunlock/memory/process_memory.h>

#include "eye_by_eye.h"

namespace uht::eyes {

// Where in a view the engine says which eye of a stereo pair it is, by a call that draws a view's decals before the base
// pass and is made only once that was asked:
//   cmp dword [view + place], 1 | ja ... | xor r9d, r9d | mov rdx, view | mov rcx, ... | call
// with the call at `at`.
std::optional<std::size_t> StereoPassAskedBefore(std::span<const std::uint8_t> code, std::size_t at);

struct DecalPass {
    std::uintptr_t function = 0;
    std::size_t stereoPassAt = 0;
    auto operator<=>(const DecalPass&) const = default;
};

// The functions of the module that are called so and name a texture DBufferA.
std::set<DecalPass> DecalPasses(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                const cameraunlock::memory::ModuleMap& module);

// Has the second view of a frame of two pass for the second of a stereo pair from the end of the first one's decals to the
// start of its own, which is when the engine asks. Answers whether this view's decals went beside the first one's.
class SecondOfTwo {
public:
    template <class Draw>
    bool Around(std::uintptr_t view, int stage, std::size_t stereoPassAt, const Draw& draw) {
        constexpr int kBeforeBasePass = 0;
        constexpr std::int32_t kFull = 0, kRightEye = 2;
        const FrameViewList* const views = stage == kBeforeBasePass ? &ViewsOf(*reinterpret_cast<const std::uintptr_t*>(view)) : nullptr;
        if (!views || views->num != 2) return draw(), false;
        const auto passOf = [&](std::uintptr_t v) -> std::int32_t& { return *reinterpret_cast<std::int32_t*>(v + stereoPassAt); };
        const std::uintptr_t second = views->views[1];
        const bool ours = second == marked_ && passOf(second) == kRightEye;
        if (ours) passOf(second) = kFull;
        marked_ = 0;
        draw();
        if (view == views->views[0] && passOf(view) == kFull && passOf(second) == kFull) {
            marked_ = second;
            passOf(marked_) = kRightEye;
        }
        return ours && view == second;
    }

private:
    std::uintptr_t marked_ = 0;
};

// Unreal 4.26 clears the textures it gathers decals in for every view that it does not take for the second of a stereo
// pair, and draws the world with them once all views' are in. Our right eye is a view like any other, so its decals wiped
// the left one's: in the GTA Trilogy bullet holes were in the right eye alone.
class DecalsOfBoth {
public:
    // `mem` and `code` must outlive it. One for the process.
    DecalsOfBoth(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code);
    DecalsOfBoth(const DecalsOfBoth&) = delete;
    DecalsOfBoth& operator=(const DecalsOfBoth&) = delete;

    // Game thread, before a frame of two eyes is handed over. An engine it is not found in is left as it is, which the log
    // says once. It stays once it is in: the renderer may be behind with a frame of two eyes when 3D goes off.
    void Hold();

private:
    using PassFn = std::uintptr_t(__fastcall*)(std::uintptr_t graph, std::uintptr_t view, std::uintptr_t, std::uintptr_t stage);
    static std::uintptr_t __fastcall PassDetour(std::uintptr_t graph, std::uintptr_t view, std::uintptr_t a, std::uintptr_t stage);
    void Find();

    const cameraunlock::memory::Memory& mem_;
    const cameraunlock::memory::LoadedModule& code_;
    DecalPass pass_;
    PassFn engines_ = nullptr;
    bool tried_ = false, said_ = false;
    SecondOfTwo second_;  // the renderer's thread only
};

}  // namespace uht::eyes
