// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "image.h"

// What drawing a frame once for each eye needs of the engine and its material system, found by
// the shape of their code in both architectures.
namespace uht::source {

// The fields of CViewSetup that place an eye's picture off the middle of its view, as the engine's
// own matrix function reads them: the edges are shares of the view's height or width, 0 at the bottom or
// left of it and 1 at the top or right.
struct EyeFields {
    std::uint32_t top = 0, bottom = 0, left = 0, right = 0;
    std::uint32_t aspect = 0;
    // `flagMask` is set in the byte at `flag` where the edges count.
    std::uint32_t flag = 0;
    std::uint8_t flagMask = 0;
    // The other fields that function reads, to hold against the ViewFields found while the game draws.
    std::uint32_t fov = 0, zNear = 0;
};

// The one place in engine.dll that tests the flag and then hands on the edges, the near and far planes and the
// field of view. Empty with the reason in `why` when none does or two disagree.
std::optional<EyeFields> FindEyeFields(const Image& engine, std::string& why);

// IMaterialSystem::GetRenderContext: the first of CMaterialSystem's `methods` that only asks tier0's
// CThreadLocalBase for this thread's context, sets it where there is none, and returns it. -1 with the reason in `why`.
struct ContextGetter {
    int slot = -1;
    bool counted = false;  // it adds a reference, which the caller lets go of through the context's slot 1
};
ContextGetter FindGetRenderContext(const Image& materials, const std::vector<Va>& methods, std::string& why);

// IMatRenderContext::GetCallQueue and what puts a functor into the queue it answers. The queued context answers a field
// of its own and the one that draws at once answers null.
struct CallQueue {
    int slot = -1;
    std::vector<Va> contexts;  // the vtables a context may have, checked before anything of it is called
    Va queueVtable = 0;        // of what GetCallQueue answers, whose slot 0 takes the functor; or
    Va enqueue = 0;            // a plain function of the queue and the functor
    // IMatRenderContext::Flush(bool), or -1 where it does nothing or is not known. What is drawn with one material after
    // another of the same is kept back until something else is drawn, by which time the picture it was for may have changed.
    int flush = -1;
};
CallQueue FindCallQueue(const Image& materials, std::string& why);

// IVRenderView::VGui_Paint hands its one argument on to the engine's vgui. The slot of that vgui's vtable it
// calls, once among `methods`, or -1 with the reason in `why`. `vgui` is the object, or 0 for whichever one it is.
int FindVguiPaint(const Image& engine, const std::vector<Va>& methods, Va vgui, std::string& why);

// The renderer's method that lists what the world draws in the view on top of its stack of views, and what gives it another
// view to do that by. `push` is the slot of its Push3DView in `renderer`, its methods. What is pushed with kNoDraw in the
// clear flags changes the stack alone. It takes `pushArguments`, which are counted before it is detoured, as it is not read here.
// build 0 with the reason in `why`.
struct WorldLists {
    Va build = 0;    // takes kListArguments
    Va current = 0;  // answers the view on top
    Va pop = 0;
    std::uint32_t viewSize = 0;  // no CViewSetup is larger
    int pushArguments = 0, popArguments = 0;
};
inline constexpr int kListArguments = 6;
inline constexpr std::uintptr_t kNoDraw = 8;
WorldLists FindWorldLists(const Image& engine, const std::vector<Va>& renderer, std::size_t push, int pushArguments, std::string& why);

// The client's function that blurs a view by how far it has moved since the last one: the one that draws with
// dev/motion_blur, which takes the view first and answers nothing. 0 with the reason in `why`.
Va FindMotionBlur(const Image& client, std::string& why);

// What gives the client's last pass over the picture its blurred edges, as in Left 4 Dead 2 on the third strike. That pass
// sharpens or blurs the middle and the edges by a strength each, and has a second blur of the edges with a switch.
struct EdgeBlur {
    Va bind = 0;               // the material proxy's OnBind; 0 where the client has no such pass, or with the reason in `why`
    std::uint32_t enable = 0;  // where the proxy has the material's switch for the second blur,
    int set = 0;               // and which of that variable's methods takes a whole number
    std::uint32_t edge = 0;    // where it has the strength at the edges,
    int setFloat = 0;          // and which of that variable's methods takes a float
    Va atEdges = 0;            // the strengths the game has for the edges and for the middle, floats; below 0 blurs
    Va middle = 0;
};
EdgeBlur FindEdgeBlur(const Image& client, std::string& why);

// Left 4 Dead 2 leaves the figure of a survivor or an infected out of its glow by a mark in the stencil, which each writes
// as it is drawn. The glow draws the ones that are not in the picture for the mark alone, and asks of each whether it was
// drawn this frame. These are the two functions that answer. Empty in a client without that glow, and with the reason in
// `why` where it has it and they are not found.
std::vector<Va> FindDrawnThisFrame(const Image& client, std::string& why);
// The Paint of the panel that lays a zoom's picture over the whole screen: Left 4 Dead 2's black scope, which bends the scene
// behind it, or the suit's dark edges and rings. It is in the slot that `paint` has in `table`, a HUD panel's of the client's.
// 0 with the reason in `why`.
Va FindZoomPicture(const Image& client, Va paint, Va table, std::string& why);

}  // namespace uht::source
