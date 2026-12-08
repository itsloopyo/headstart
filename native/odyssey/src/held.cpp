// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "held.h"

#include "discover.h"

namespace uht::odyssey::view {

std::string HeldBy(const std::optional<int>& inputClass, const found::InputClasses& classes) {
    if (!inputClass) return "there is no client (a load)";
    const int c = *inputClass;
    if (c == classes.pc || c == classes.freeLook || c == classes.dialog) return {};
    if (c == classes.gui) return "a menu is open";
    if (c == classes.movie) return "a movie is playing";
    if (c == classes.miniGame) return "a minigame is on";
    return "the client asks for input class " + std::to_string(c);
}

}  // namespace uht::odyssey::view
