// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <stdexcept>
#include <utility>

#include "shape.h"

// Which generation the game is, by its main loop's calls on the scene, and
// the rest of discovery for it: HPL1 in discover1.cpp, HPL2 in discover2.cpp.
namespace uht::hpl::found {
namespace {

Found* g_found = nullptr;

}  // namespace

Found Discover(const code::Code& c) {
    const std::int32_t scene = shape::SceneOffset(c);
    const std::vector<std::uintptr_t> calls = shape::SceneCalls(c, scene);
    if (calls.size() == 2) return shape::DiscoverHpl1(c, calls);
    if (calls.size() != 1)
        shape::Fail("the main loop makes " + std::to_string(calls.size()) + " calls on the scene, not HPL2's one render or HPL1's cull and render");
    return shape::DiscoverHpl2(c, calls[0]);
}

const Found& Get() {
    if (!g_found) throw std::logic_error("found::Get before found::Install");
    return *g_found;
}

void Install(Found found) {
    if (g_found) throw std::logic_error("found::Install twice");
    g_found = new Found(std::move(found));
}

}  // namespace uht::hpl::found
