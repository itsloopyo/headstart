// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cull.h"

#include <atomic>
#include <cstring>
#include <optional>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "state.h"
#include "view_hook.h"

namespace uht::nms::cull {
namespace {

namespace log = ::cameraunlock::logging;

// How often the tally is logged, in hand-overs.
constexpr std::uint64_t kLogEvery = 3000;

CullView g_view;
std::atomic<std::uint64_t> g_handed{0}, g_unposed{0}, g_notClean{0};
std::atomic<bool> g_loggedHanded{false}, g_loggedNotClean{false}, g_loggedUnread{false};

void Count(std::atomic<std::uint64_t>& which) {
    ++which;
    const std::uint64_t handed = g_handed.load(), unposed = g_unposed.load(), notClean = g_notClean.load();
    if ((handed + unposed + notClean) % kLogEvery == 1)
        log::Line("cull: %llu frame(s) culled with the drawn view, %llu not posed, %llu whose cull camera was not the frame's clean one",
                  static_cast<unsigned long long>(handed), static_cast<unsigned long long>(unposed), static_cast<unsigned long long>(notClean));
}

void OnHandOff(CONTEXT& context) {
    const std::uintptr_t state = ::cameraunlock::hooks::hw_breakpoint::GeneralRegister(context, g_view.stateReg);
    float drawn[kRowFloats], cullRows[kRowFloats];
    if (!cameraunlock::memory::SafeCopy(drawn, state + g_view.drawn, sizeof(drawn)) || !cameraunlock::memory::SafeCopy(cullRows, state + g_view.cull, sizeof(cullRows))) {
        if (!g_loggedUnread.exchange(true))
            log::Line("cull: the play state at %p does not read; its cull camera is left as the engine has it", reinterpret_cast<void*>(state));
        return;
    }
    // The frame the state holds, which need not be the newest commit's.
    const std::optional<view::Pair> pair = view::PairDrawnAs(drawn);
    if (!pair) {
        Count(g_unposed);
        return;
    }
    if (!HandOver(drawn, cullRows, pair->clean)) {
        if (!g_loggedNotClean.exchange(true))
            log::Line("cull: the play state's cull camera is not its frame's clean camera, so it is left as the engine has it");
        Count(g_notClean);
        return;
    }
    std::memcpy(reinterpret_cast<void*>(state + g_view.cull), cullRows, sizeof(cullRows));
    if (!g_loggedHanded.exchange(true))
        log::Line("cull: the renderer's cull camera (play state +0x%X) was handed the drawn view (+0x%X)", g_view.cull, g_view.drawn);
    Count(g_handed);
}

}  // namespace

breakpoint::Trap Install(const CullView& view, std::uintptr_t moduleBase) {
    g_view = view;
    log::Line("cull: the play state's test of its cull camera against the drawn view (RVA 0x%X, state in register %d) is to be trapped", view.at, view.stateReg);
    return {moduleBase + view.at, OnHandOff};
}

}  // namespace uht::nms::cull
