// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>
#include <cameraunlock/unreal/ue_reflection.h>

// What 3D (stereo_view.h) has to know of an engine that reflects none of it, told by shape rather than
// from a table of builds. Everything here reads through Memory only.
namespace uht::ue {

namespace cu = ::cameraunlock::unreal;

// ULocalPlayer's share of the viewport: Origin and Size, two FVector2D of the build's reals, that lie
// between two properties it does reflect. The offset of Origin, or 0 with `why`.
std::int32_t FindViewportShare(const cu::Reflection& refl, std::string& why);

// The FSceneViewStateReference a LocalPlayer's view is drawn with (what temporal effects and occlusion
// remember from frame to frame): the first one it holds, or the array that holds them.
struct ViewStateSlot {
    std::size_t at = 0;
    bool array = false;
    // What two players trade to draw with each other's: the reference's pointer, or the array's three fields.
    std::size_t SwapAt() const { return array ? at : at + 8; }
    std::size_t SwapSize() const { return array ? 16 : 8; }
    // The view state itself that `player` is drawn with, 0 before the first frame.
    std::uintptr_t Of(const cameraunlock::memory::Memory& mem, std::uintptr_t player) const {
        return array ? mem.Ptr(mem.Ptr(player + at) + 8) : mem.Ptr(player + at + 8);
    }
};
std::optional<ViewStateSlot> FindViewState(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                           std::uintptr_t player, std::size_t from, std::size_t to);

// Where in the first `span` bytes at `object` two int32 in a row are `width` and `height`.
std::optional<std::size_t> FindSize(const cameraunlock::memory::Memory& mem, std::uintptr_t object, std::size_t span, std::int32_t width, std::int32_t height);

// The x and y scale of the perspective projection an FSceneView holds: the first matrix of its shape,
// in reals of `real` bytes. Reversed or not, off centre or not.
std::optional<std::array<double, 2>> FindProjection(const cameraunlock::memory::Memory& mem, std::uintptr_t view, std::size_t span, std::size_t real);

// The rectangle (left, top, right, bottom) two views draw into, each in a screen of `width` by `height` that starts `apart`
// further right for the second: `width` in one picture of both, 0 where each has its own. A view has the part of the screen
// it is given and the part its camera's own shape leaves it, and this is the narrower. Where each has its own, only one in
// the middle of it is told from other numbers.
std::optional<std::array<std::int32_t, 4>> FindEyeRects(const cameraunlock::memory::Memory& mem, std::uintptr_t left, std::uintptr_t right,
                                                        std::size_t span, std::int32_t width, std::int32_t height, std::int32_t apart);

// Where an FSceneView says whose exposure it is drawn with, by two views with a view state of their own each. It is the
// third place a view has its state in, after its own and the options it was made from. Nothing for an engine that has only
// those two, also where another view with the same states lies right behind in memory. `span` is no more than the two are apart.
std::optional<std::size_t> FindExposure(const cameraunlock::memory::Memory& mem, std::uintptr_t left, std::uintptr_t leftState, std::uintptr_t right,
                                        std::uintptr_t rightState, std::size_t span);

// The pointers in the first `span` bytes at `object` past its own vtable, to objects with a vtable in the module.
std::vector<std::uintptr_t> ObjectsIn(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t object, std::size_t span);

// A virtual function of an FRenderTarget that hands out the address of what is right after its vtable, or of
// a field `into` the object that is there.
struct TextureGetter {
    std::size_t slot;
    std::optional<std::uint8_t> into;
};

// What an FRenderTarget holds right after its vtable. In Epic's engine that is its texture. In Edith Finch's own
// (4.12) it is the engine's pooled target, which has the texture in it, for drawing on and for reading from.
struct HeldTexture {
    std::uintptr_t held = 0, texture = 0;
    std::vector<TextureGetter> getters;
};

// The slots of an FRenderTarget's vtable a getter is looked for in.
constexpr std::size_t kTextureGetters = 6;

// The FRenderTarget inside a render target's resource, told by the code of its getters, as builds have one to
// three and lay them out in either order. `is` says whether an engine texture is the one that is looked for.
std::optional<HeldTexture> FindHeldTexture(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t resource,
                                           std::size_t span, const std::function<bool(std::uintptr_t)>& is);

}  // namespace uht::ue
