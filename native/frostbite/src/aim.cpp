// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim.h"

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "player.h"

namespace uht::frostbite::aim {
namespace {

struct State {
    found::Aim aim;
    bool saidOdd = false;
};
State* g = nullptr;

}  // namespace

void Install(const found::Aim& aim) { g = new State{aim}; }

bool Installed() { return g != nullptr; }

bool Raised() {
    using cameraunlock::memory::SafeRead;
    if (!g) return false;
    std::uintptr_t character = 0, held = 0;
    std::uint8_t raised = 0;
    if (player::Character(character)) return false;
    if (!SafeRead(character + g->aim.held, held) || !held) return false;
    if (!SafeRead(character + g->aim.state + found::kStateRaised, raised)) return false;
    if (raised > 1 && !g->saidOdd) {
        g->saidOdd = true;
        ::cameraunlock::logging::Line("ads: the gun's state reads %u where 0 or 1 was expected, so the gun is taken to be down",
                                      static_cast<unsigned>(raised));
    }
    return raised == 1;
}

}  // namespace uht::frostbite::aim
