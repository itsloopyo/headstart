// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/memory/memory_view.h>
#include <cameraunlock/memory/process_memory.h>

namespace uht::eyes {

// What an FSceneViewFamily begins with: the engine's TArray of the views of one frame.
struct FrameViewList {
    std::uintptr_t* views;
    std::int32_t num, max;
};

// Calls `render` for a frame of `left` alone and then for one of `right` alone, and leaves the list as it was. False,
// with nothing called, where the list holds anything but these two.
template <class Render>
bool OneByOne(FrameViewList& list, std::uintptr_t left, std::uintptr_t right, const Render& render) {
    if (list.num != 2 || list.views[0] != left || list.views[1] != right) return false;
    list.num = 1;
    render();
    std::swap(list.views[0], list.views[1]);
    render();
    std::swap(list.views[0], list.views[1]);
    list.num = 2;
    return true;
}

// Of `callers`, innermost first, the game's functions between two of ours: `root` answers which function of the game's an
// address is in, or 0. Empty where none of ours called them.
template <class Root>
std::vector<std::uintptr_t> GamesBetweenOurs(std::span<void* const> callers, const Root& root) {
    std::vector<std::uintptr_t> games;
    for (void* const caller : callers) {
        if (const std::uintptr_t function = root(reinterpret_cast<std::uintptr_t>(caller))) games.push_back(function);
        else if (!games.empty()) return games;
    }
    return {};
}

// Hands the engine's renderer a frame's two eyes as two frames of one view each. For an engine that draws something for the
// first view of a frame alone, which every view is then drawn with: in ABZU (its own 4.12) that is the water's surface,
// which the light on the whole scene comes through.
class EyeByEye {
public:
    // `mem` and `code` must outlive it. One for the process.
    EyeByEye(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code);
    EyeByEye(const EyeByEye&) = delete;
    EyeByEye& operator=(const EyeByEye&) = delete;

    // Game thread, inside the game's GameViewportClient::Draw, which a function of ours called: `family` holds these two
    // views and is about to be drawn. Throws where the way the engine hands a frame to its renderer is not found.
    void Next(std::uintptr_t family, std::uintptr_t left, std::uintptr_t right);
    // Game thread, once that is over, which leaves the scene out while it has something else to show.
    void Over();
    // Game thread: gives the engine its own function back. Answers why it could not, or nothing.
    std::string LetGo();

private:
    using RenderFn = void(__fastcall*)(void* module, void* canvas, std::uintptr_t family);
    static void __fastcall RenderDetour(void* module, void* canvas, std::uintptr_t family);
    void Find();

    const cameraunlock::memory::Memory& mem_;
    const cameraunlock::memory::LoadedModule& code_;
    std::uintptr_t function_ = 0;
    RenderFn engines_ = nullptr;
    bool on_ = false, said_ = false;
    int missed_ = 0;  // frames in a row that did not come
    std::uintptr_t family_ = 0, left_ = 0, right_ = 0;  // 0 but from Next until the frame is handed over
};

}  // namespace uht::eyes
