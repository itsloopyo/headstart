// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>

#include "cry_lens.h"
#include "vr/vr_math.h"

// One eye's lens in a CCamera. SetFrustum's lens is even: as much to the left as to the right, and as much up as down.
// Kingdom Come's camera has four floats more, right after the far edge, that its renderer adds to the edges of the
// projection on the near plane, in metres: left, right, bottom, top (WHGame.dll with the link time 0x69CCD815, 0x2D6E16 to
// 0x2D6E48: left = -near * tan(fov / 2) * ratio + camera[+0x74], and so on to +0x80). Where another game has them, if it
// does, is to be read off its own renderer before anything is written there.
namespace uht::cry::lens {

// Float indexes into the camera: SetFrustum's lens, and the first of the four.
struct EyeLayout {
    Layout lens;
    std::size_t offsets = 0;
};

struct SavedEye {
    Saved lens;
    float ratio = 0;
    float offsets[4]{};
};

inline SavedEye SaveEye(const float* camera, const EyeLayout& layout) {
    SavedEye s;
    s.lens = Save(camera, layout.lens);
    s.ratio = camera[layout.lens.ratio];
    for (std::size_t i = 0; i < 4; ++i) s.offsets[i] = camera[layout.offsets + i];
    return s;
}

inline void PutEye(float* camera, const EyeLayout& layout, const SavedEye& s) {
    Put(camera, layout.lens, s.lens);
    camera[layout.lens.ratio] = s.ratio;
    for (std::size_t i = 0; i < 4; ++i) camera[layout.offsets + i] = s.offsets[i];
}

// The camera's lens redrawn to end at `edges`. The even lens under the offsets reaches as far to either side as the
// farther edge does, because UpdateFrustum works the culling planes out from that one alone (0x300B30 in the same file),
// and they then hold all that the eye sees. UpdateFrustum has to run after it. The projection plane's edge comes out in parts of pixels, so
// Matches is for a camera that has its own lens back.
inline void DrawEye(float* camera, const EyeLayout& layout, const vr::Edges& edges) {
    const float across = std::fmax(edges.right, -edges.left), up = std::fmax(edges.up, -edges.down);
    const std::size_t nearest = layout.lens.edges[0];
    const float nearPlane = camera[nearest + 1];
    for (int k = 0; k < 3; ++k) {
        float* e = camera + layout.lens.edges[k];
        if (k == layout.lens.pixels) {
            e[0] = -e[2] * across / up;
            e[1] = e[2] / up;
        } else {
            e[0] = -e[1] * across;
            e[2] = e[1] * up;
        }
    }
    camera[layout.lens.fov] = 2 * std::atan(up);
    camera[layout.lens.ratio] = across / up;
    float* offsets = camera + layout.offsets;
    offsets[0] = nearPlane * (edges.left + across);
    offsets[1] = nearPlane * (edges.right - across);
    offsets[2] = nearPlane * (edges.down + up);
    offsets[3] = nearPlane * (edges.up - up);
}

// Moves the camera `metres` along its own right, where its Matrix34 has that.
inline void Aside(float* camera, float metres) {
    for (int row = 0; row < 3; ++row) camera[row * 4 + 3] += camera[row * 4] * metres;
}

}  // namespace uht::cry::lens
