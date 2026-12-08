// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "window_aspect.h"

#include <Windows.h>

#include <atomic>
#include <utility>

namespace uht::mtf::view {
namespace {

BOOL CALLBACK PickLargestWindow(HWND window, LPARAM param) {
    auto& best = *reinterpret_cast<std::pair<HWND, LONG>*>(param);
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    RECT r{};
    if (owner != GetCurrentProcessId() || !IsWindowVisible(window) || !GetClientRect(window, &r)) return TRUE;
    if (const LONG area = r.right * r.bottom; area > best.second) best = {window, area};
    return TRUE;
}

}  // namespace

bool WindowAspect(float& aspect) {
    static std::atomic<HWND> found{nullptr};
    HWND w = found.load(std::memory_order_acquire);
    if (!w || !IsWindow(w) || !IsWindowVisible(w)) {
        std::pair<HWND, LONG> best{nullptr, 0};
        EnumWindows(&PickLargestWindow, reinterpret_cast<LPARAM>(&best));
        w = best.first;
        found.store(w, std::memory_order_release);
    }
    RECT r{};
    if (!w || !GetClientRect(w, &r) || r.right <= 0 || r.bottom <= 0) return false;
    aspect = static_cast<float>(r.right) / static_cast<float>(r.bottom);
    return true;
}

}  // namespace uht::mtf::view
