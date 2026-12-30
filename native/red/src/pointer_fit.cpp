// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "pointer_fit.h"

#include <atomic>
#include <cstdint>

#include "imports.h"

namespace uht::red::pointer {
namespace {

std::atomic<std::uint64_t> g_picture{0};  // its width over its height, in one so that no caller sees half a change

SIZE PictureNow() {
    const std::uint64_t both = g_picture.load(std::memory_order_relaxed);
    return {static_cast<LONG>(both >> 32), static_cast<LONG>(both & 0xFFFFFFFF)};
}

}  // namespace

void Picture(SIZE size) {
    g_picture.store(static_cast<std::uint64_t>(size.cx) << 32 | static_cast<std::uint32_t>(size.cy), std::memory_order_relaxed);
}

BOOL WINAPI ToPicture(HWND window, LPPOINT at) {
    if (!ScreenToClient(window, at)) return FALSE;
    const SIZE picture = PictureNow();
    RECT inside{};
    if (picture.cx && GetClientRect(window, &inside)) *at = Fit(*at, {inside.right, inside.bottom}, picture);
    return TRUE;
}

BOOL WINAPI ToScreen(HWND window, LPPOINT at) {
    const SIZE picture = PictureNow();
    RECT inside{};
    if (picture.cx && GetClientRect(window, &inside)) *at = FitInside(*at, picture, {inside.right, inside.bottom});
    return ClientToScreen(window, at);
}

void Install() {
    imports::Replace("user32.dll", "ScreenToClient", &ToPicture);
    imports::Replace("user32.dll", "ClientToScreen", &ToScreen);
}

}  // namespace uht::red::pointer
