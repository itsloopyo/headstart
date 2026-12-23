// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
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
};
std::optional<ViewStateSlot> FindViewState(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                           std::uintptr_t player, std::size_t from, std::size_t to);

// Where in the first `span` bytes at `object` two int32 in a row are `width` and `height`.
std::optional<std::size_t> FindSize(const cameraunlock::memory::Memory& mem, std::uintptr_t object, std::size_t span, std::int32_t width, std::int32_t height);

// The x and y scale of the perspective projection an FSceneView holds: the first matrix of its shape,
// in reals of `real` bytes. Reversed or not, off centre or not.
std::optional<std::array<double, 2>> FindProjection(const cameraunlock::memory::Memory& mem, std::uintptr_t view, std::size_t span, std::size_t real);

// The rectangle (left, top, right, bottom) two views draw into, side by side in a picture of two
// screens `width` by `height`: where the second's is the first's, `width` further right. A view has the
// part of the screen it is given and the part its camera's own shape leaves it, and this is the narrower.
std::optional<std::array<std::int32_t, 4>> FindEyeRects(const cameraunlock::memory::Memory& mem, std::uintptr_t left, std::uintptr_t right,
                                                        std::size_t span, std::int32_t width, std::int32_t height);

// The pointers in the first `span` bytes at `object` past its own vtable, to objects with a vtable in the module.
std::vector<std::uintptr_t> ObjectsIn(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t object, std::size_t span);

// The FRenderTarget inside a render target's resource, which holds the texture `rhi` right after its
// vtable: the slot of the plain GetRenderTargetTexture() in that vtable, told by its code (it hands out
// the address of that field), as builds have one to three overloads and lay them out in either order.
// 0 when the resource holds none.
std::size_t FindRenderTargetGetter(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t resource,
                                   std::size_t span, std::uintptr_t rhi);

}  // namespace uht::ue
