// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "client_aspect.h"

#include <Windows.h>

namespace uht::cathode {
namespace {

// A client smaller than this either way is not one the game draws into.
constexpr LONG kMinClientPixels = 64;

HWND g_window = nullptr;

BOOL CALLBACK FindWindowOf(HWND h, LPARAM out) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r{};
    GetClientRect(h, &r);
    if (r.right - r.left < kMinClientPixels || r.bottom - r.top < kMinClientPixels) return TRUE;
    *reinterpret_cast<HWND*>(out) = h;
    return FALSE;
}

}  // namespace

std::optional<double> ClientAspect() {
    RECT r{};
    if (!g_window || !IsWindow(g_window) || !GetClientRect(g_window, &r) || r.bottom - r.top < kMinClientPixels) {
        g_window = nullptr;
        EnumWindows(&FindWindowOf, reinterpret_cast<LPARAM>(&g_window));
        if (!g_window || !GetClientRect(g_window, &r) || r.bottom - r.top < kMinClientPixels) return std::nullopt;
    }
    return static_cast<double>(r.right - r.left) / (r.bottom - r.top);
}

}  // namespace uht::cathode
