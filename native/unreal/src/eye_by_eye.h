// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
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

// The views of the frame at `family`. They are its first field, and UE 5.7 has given it a vtable before that: the words
// where the count and the room would be are then a pointer's.
inline FrameViewList& ViewsOf(std::uintptr_t family) {
    constexpr std::int32_t kMostRoom = 1024;
    auto& first = *reinterpret_cast<FrameViewList*>(family);
    const bool list = first.num >= 0 && first.num <= first.max && first.max <= kMostRoom;
    return list ? first : *reinterpret_cast<FrameViewList*>(family + sizeof(void*));
}

// Where the frame at `family` has the FRenderTarget `into` it is drawn into, which is among its first fields, or null.
inline std::uintptr_t* RenderTargetIn(std::uintptr_t family, std::uintptr_t into) {
    constexpr std::size_t kWords = 0x100 / sizeof(std::uintptr_t);
    auto* const words = reinterpret_cast<std::uintptr_t*>(family);
    auto* const at = std::find(words, words + kWords, into);
    return at == words + kWords ? nullptr : at;
}

// The upscalers a frame is given as it is handed to the renderer, at `fields` of it, and deletes at its end. An upscaler
// stays away from a frame that has one: handed over again as it was, the frame had DLSS's of the time before, and Subnautica
// 2 (5.7) died drawing it.
class Upscalers {
public:
    Upscalers(std::uintptr_t family, const std::set<std::size_t>& fields) {
        for (const std::size_t at : fields)
            if (auto* const field = reinterpret_cast<std::uintptr_t*>(family + at); !*field) given_.push_back(field);
    }
    // Deletes those it was given since, as the frame does.
    void Delete() const {
        for (std::uintptr_t* const field : given_) {
            const std::uintptr_t upscaler = std::exchange(*field, 0);
            if (!upscaler) continue;
            constexpr unsigned kAndFree = 1;
            (**reinterpret_cast<void(__fastcall***)(std::uintptr_t, unsigned)>(upscaler))(upscaler, kAndFree);
        }
    }

private:
    std::vector<std::uintptr_t*> given_;
};

// What a frame of two eyes is, and what is different in the right eye's own.
struct Frame {
    std::uintptr_t family = 0;            // the FSceneViewFamily
    std::uintptr_t left = 0, right = 0;   // the views in it
    std::uintptr_t* into = nullptr;       // where the family has its render target, or null where both eyes go into it
    std::uintptr_t rights = 0;            // the render target of the right eye
};

// Calls `render` for a frame of the left view alone and then for one of the right view alone, and leaves the family as it
// was. False, with nothing called, where it holds anything but these two.
template <class Render>
bool OneByOne(const Frame& frame, const std::set<std::size_t>& upscalers, const Render& render) {
    FrameViewList& list = ViewsOf(frame.family);
    if (list.num != 2 || list.views[0] != frame.left || list.views[1] != frame.right) return false;
    const Upscalers given(frame.family, upscalers);
    list.num = 1;
    render();
    given.Delete();
    std::swap(list.views[0], list.views[1]);
    const std::uintptr_t both = frame.into ? std::exchange(*frame.into, frame.rights) : 0;
    render();
    if (frame.into) *frame.into = both;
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
// which the light on the whole scene comes through. Or for one that draws as though a view began at the left edge of the
// picture: in Subnautica 2 (its own 5.7) the haze of the water was missing from the right eye.
class EyeByEye {
public:
    // `mem` and `code` must outlive it. One for the process.
    EyeByEye(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code);
    EyeByEye(const EyeByEye&) = delete;
    EyeByEye& operator=(const EyeByEye&) = delete;

    // What the frame of the right eye is drawn into where that is not what the left one's is.
    struct Apart {
        std::uintptr_t both = 0;      // the FRenderTarget that the frame was made with
        std::uintptr_t right = 0;     // the one for the right eye
        bool upscaled = false;        // the engine has a frame bring upscalers of its own, as Unreal 5 does and 4 does not
        std::function<void()> after;  // once the renderer has been handed both
    };

    // Game thread, inside the game's GameViewportClient::Draw, which a function of ours called: `family` holds these two
    // views and is about to be drawn. Throws where the way the engine hands a frame to its renderer is not found.
    void Next(std::uintptr_t family, std::uintptr_t left, std::uintptr_t right, Apart apart);
    // Game thread, once that is over. Whether the renderer was handed the two that Next was told of, if it was. It is not
    // while the game has something else to show than the scene.
    bool Over();
    // Where the renderer is handed a frame, in the game's module.
    std::uintptr_t FunctionRva() const { return function_ - code_.Map().base; }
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
    std::set<std::size_t> upscalers_;  // where a frame has them
    bool on_ = false, said_ = false;
    Frame frame_;  // with no family but from Next until the frame is handed over
    std::function<void()> after_;
};

}  // namespace uht::eyes
