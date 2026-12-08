// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game_screen.h"

#include <Windows.h>

#include <atomic>

#include <cameraunlock/os/game_window.h>

namespace uht::screen {

bool GameWindowSize(double& width, double& height) {
    static std::atomic<HWND> s_window{nullptr};
    HWND window = s_window.load(std::memory_order_relaxed);
    if (!window || !IsWindow(window)) {
        window = cameraunlock::os::FindGameWindow();
        s_window.store(window, std::memory_order_relaxed);
    }
    RECT client{};
    if (!window || !GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) return false;
    width = client.right;
    height = client.bottom;
    return true;
}

}  // namespace uht::screen
