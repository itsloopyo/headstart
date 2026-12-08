// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>

#include "rw_types.h"

namespace uht::rw {
namespace {

Layout g_layout;
bool g_yUp = false;

}  // namespace

const Layout& CurrentLayout() { return g_layout; }

void SetLayout(const Layout& layout) { g_layout = layout; }

bool WorldYUp() { return g_yUp; }

void SetWorldYUp(bool yUp) { g_yUp = yUp; }

namespace frame {

std::size_t Extent() {
    const Layout& l = g_layout;
    std::size_t out = kParent + 4;
    for (const std::size_t matrix : {l.frameModelling, l.frameLtm})
        if (matrix) out = std::max(out, matrix + sizeof(Matrix));
    for (const std::size_t pointer : {l.frameRoot, l.frameChild, l.frameNext})
        if (pointer) out = std::max(out, pointer + 4);
    return out;
}

}  // namespace frame
}  // namespace uht::rw
