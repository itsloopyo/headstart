// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <utility>

#include <cameraunlock/memory/memory_view.h>
#include <cameraunlock/memory/process_memory.h>

#include "eye_by_eye.h"

namespace uht::eyes {

// The renderer's loop over the frame's primitives that have particle lights, each asked to add its own to one list:
//   mov item, [step] | mov rcx, [item + proxy] | the frame in rdx | the list in r8 | mov rax, [rcx] | call [rax + slot] | step += 8
// with the second to the fourth in any order. Where `code` has it, with that `mov rax, [rcx]` at `at`: how far into what a
// register holds the list is.
std::optional<std::size_t> GathersLights(std::span<const std::uint8_t> code, std::size_t at);

struct LightGatherer {
    std::uintptr_t function = 0;
    std::size_t listAt = 0;  // the list's place in the second argument
    auto operator<=>(const LightGatherer&) const = default;
};

// The functions of the module that have that loop.
std::set<LightGatherer> LightGatherers(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                       const cameraunlock::memory::ModuleMap& module);

// Where in the renderer its frame of two views is: each of the two says that it is that frame's.
std::optional<std::size_t> FrameOfTwoIn(const cameraunlock::memory::Memory& mem, std::uintptr_t renderer);

// The engine's FSimpleLightArray: the lights, the places they are seen at, and which places are whose.
struct LightList {
    struct Array {
        std::uintptr_t data;
        std::int32_t num, max;
    };
    Array lights, places, whose;

    // The renderer takes a light's place by its own number where there are as many of both, and by `whose` where not.
    bool Unreadable() const { return lights.num != places.num && whose.num < lights.num; }
};

// Calls `gather`, and where it leaves `list` unreadable, again for a list without anything and the frame that `frame`
// gives, or 0, with the first of its two views alone. Whether it did.
template <class Frame, class Gather>
bool GatherReadable(LightList& list, const Frame& frame, const Gather& gather) {
    gather();
    if (!list.Unreadable()) return false;
    const std::uintptr_t family = frame();
    if (!family) return false;
    FrameViewList& views = ViewsOf(family);
    if (views.num != 2) return false;
    list.lights.num = list.places.num = list.whose.num = 0;
    views.num = 1;
    gather();
    views.num = 2;
    return true;
}

// Unreal's Cascade gives a particle's light a place for each view in the frame, and says whose they are only in a list where
// something else has begun to. The renderer reads that without a look whether it is there: the first frame of two eyes near
// a fire in Dead Island 2 (4.25) read address 0. All the places of a light are the same but for a share of the view's
// exposure, and no light is left out for a view that does not see it, so both eyes can be lit by the first one's.
class ParticleLights {
public:
    // `mem` and `code` must outlive it. One for the process.
    ParticleLights(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code);
    ParticleLights(const ParticleLights&) = delete;
    ParticleLights& operator=(const ParticleLights&) = delete;

    // Game thread, before a frame of two eyes is handed over. An engine it is not found in is left as it is, which the log
    // says once. It stays once it is in: the renderer may be behind with a frame of two eyes when 3D goes off.
    void Hold();

private:
    using GatherFn = std::uintptr_t(__fastcall*)(std::uintptr_t renderer, std::uintptr_t, std::uintptr_t, std::uintptr_t);
    static std::uintptr_t __fastcall GatherDetour(std::uintptr_t renderer, std::uintptr_t a, std::uintptr_t b, std::uintptr_t c);
    void Find();

    const cameraunlock::memory::Memory& mem_;
    const cameraunlock::memory::LoadedModule& code_;
    LightGatherer gatherer_;
    GatherFn engines_ = nullptr;
    bool tried_ = false;
    // The renderer's thread only.
    std::optional<std::size_t> frameAt_;
    bool said_ = false, saidLost_ = false;
};

}  // namespace uht::eyes
